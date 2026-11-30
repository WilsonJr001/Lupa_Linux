// Leitor de tela: Orca + Speech Dispatcher.
//
// O Orca é iniciado como processo separado, com um diretório de preferências
// próprio (`orca -u DIR`) cujo `user-settings.conf` é gerado pela lupa. A fala
// usa um daemon do Speech Dispatcher iniciado pela lupa, com socket e
// configuração isolados (variável SPEECHD_ADDRESS), para não interferir no
// Speech Dispatcher do sistema.
//
// Nada aqui depende de D-Bus: o Orca 48 não expõe serviço, então o controle é
// por processo (posix_spawn/SIGTERM) e pelo arquivo de configuração.

#include "ScreenReader.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

extern char** environ;

namespace LupaLinux {

namespace {

std::string exeDirPath() {
    char buf[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return "";
    buf[n] = '\0';
    const std::string path(buf);
    const auto slash = path.find_last_of('/');
    return slash == std::string::npos ? "" : path.substr(0, slash);
}

bool fileExists(const std::string& path) {
    return !path.empty() && access(path.c_str(), F_OK) == 0;
}

bool writeFileAtomic(const std::string& path, const std::string& content) {
    std::error_code ec;
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out << content;
        if (!out) return false;
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        std::filesystem::rename(tmp, path, ec);
    }
    return !ec;
}

std::string shellQuote(const std::string& text) {
    std::string out = "'";
    for (char c : text) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    return out + "'";
}

// Copia o ambiente atual, trocando/removendo as variáveis informadas.
std::vector<std::string> buildEnv(const std::vector<std::string>& extra) {
    std::vector<std::string> env;
    auto overridden = [&](const std::string& entry) {
        const auto eq = entry.find('=');
        const std::string key = entry.substr(0, eq);
        for (const auto& e : extra) {
            const auto eeq = e.find('=');
            if (e.substr(0, eeq) == key) return true;
        }
        return false;
    };
    for (char** it = environ; it && *it; ++it) {
        if (!overridden(*it)) env.push_back(*it);
    }
    for (const auto& e : extra) env.push_back(e);
    return env;
}

std::vector<char*> toArgv(std::vector<std::string>& storage) {
    std::vector<char*> argv;
    for (auto& s : storage) argv.push_back(const_cast<char*>(s.c_str()));
    argv.push_back(nullptr);
    return argv;
}

bool waitForFile(const std::string& path, int timeoutMs) {
    for (int waited = 0; waited < timeoutMs; waited += 50) {
        if (fileExists(path)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return fileExists(path);
}

bool waitForExit(pid_t pid, int timeoutMs) {
    for (int waited = 0; waited < timeoutMs; waited += 20) {
        int status = 0;
        const pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid || (r == -1 && errno == ECHILD)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

bool runCapture(const std::vector<std::string>& argv,
                const std::vector<std::string>& extraEnv,
                std::string& out) {
    int fds[2];
    if (pipe(fds) != 0) return false;

    std::vector<std::string> args = argv;
    std::vector<char*> argvp = toArgv(args);
    std::vector<std::string> env = buildEnv(extraEnv);
    std::vector<char*> envp = toArgv(env);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, fds[0]);
    posix_spawn_file_actions_addclose(&actions, fds[1]);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);

    pid_t pid = -1;
    const int rc = posix_spawnp(&pid, argvp[0], &actions, nullptr, argvp.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    close(fds[1]);
    if (rc != 0) {
        close(fds[0]);
        return false;
    }

    out.clear();
    char buf[4096];
    ssize_t n = 0;
    while ((n = read(fds[0], buf, sizeof(buf))) > 0) out.append(buf, static_cast<size_t>(n));
    close(fds[0]);

    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::string jsonEscape(const std::string& text) {
    std::string out;
    for (char c : text) {
        if (c == '"' || c == '\\') { out += '\\'; out += c; }
        else if (static_cast<unsigned char>(c) < 0x20) out += ' ';
        else out += c;
    }
    return out;
}

std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    const auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Assinatura das opções do leitor: usada para só reiniciar o Orca quando algo
// do leitor mudou (o SIGHUP também chega ao mudar zoom, cores etc.).
std::string readerSignature(const LupaSettings& s) {
    std::ostringstream o;
    o << s.ScreenReaderVoice << '|' << s.ScreenReaderModule << '|' << s.ScreenReaderRate << '|'
      << s.ScreenReaderPitch << '|' << s.ScreenReaderVolume << '|' << s.ScreenReaderPunctuation << '|'
      << s.ScreenReaderVerbosity << '|' << s.ScreenReaderKeyEcho << s.ScreenReaderEchoByCharacter
      << s.ScreenReaderEchoByWord << s.ScreenReaderModifierKeys << s.ScreenReaderFunctionKeys
      << s.ScreenReaderNavigationKeys << s.ScreenReaderPunctuationKeys << s.ScreenReaderToolTips
      << s.ScreenReaderMouseReview << s.ScreenReaderSounds;
    return o.str();
}

// Heurística para a voz pt-BR embutida (espeak): as demais vozes ficam sem
// idioma fixo e o Orca usa o idioma da sessão.
std::string languageForVoice(const std::string& voice, std::string& dialect) {
    dialect.clear();
    const std::string lower = [&] {
        std::string l = voice;
        std::transform(l.begin(), l.end(), l.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return l;
    }();
    if (lower.rfind("brazil", 0) == 0 || lower.rfind("pt-br", 0) == 0 ||
        lower.rfind("pt_br", 0) == 0) {
        dialect = "BR";
        return "pt";
    }
    if (lower.rfind("portugal", 0) == 0 || lower.rfind("pt-pt", 0) == 0) {
        dialect = "PT";
        return "pt";
    }
    return "";
}

} // namespace

// ---------------------------------------------------------------------------
// Caminhos
// ---------------------------------------------------------------------------

std::string ScreenReader::runtimeDir() {
    std::filesystem::path base;
    if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && *xdg) {
        base = xdg;
    } else {
        base = std::filesystem::path("/tmp") / ("lupa_linux-" + std::to_string(getuid()));
    }
    const auto dir = base / "lupa_linux";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace, ec);
    return dir.string();
}

std::string ScreenReader::socketPath() {
    return runtimeDir() + "/speechd.sock";
}

std::string ScreenReader::statusPath() {
    return runtimeDir() + "/leitor.status";
}

std::string ScreenReader::speechRoot() {
    const std::string dir = exeDirPath();
    if (dir.empty()) return "";
    const auto root = std::filesystem::path(dir) / "leitor";
    if (fileExists((root / "bin" / "speech-dispatcher").string()) ||
        fileExists((root / "orca").string())) {
        return root.string();
    }
    return "";
}

std::string ScreenReader::orcaPrefsDir() const {
    std::filesystem::path base;
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) {
        base = xdg;
    } else if (const char* home = std::getenv("HOME"); home && *home) {
        base = std::filesystem::path(home) / ".local" / "share";
    } else {
        base = ".";
    }
    return (base / "lupa_linux" / "leitor_de_tela").string();
}

std::string ScreenReader::logPath(const std::string& name) const {
    return runtimeDir() + "/log/" + name;
}

std::string ScreenReader::voiceLanguage(const std::string& voice) const {
    std::string dialect;
    return languageForVoice(voice, dialect);
}

// ---------------------------------------------------------------------------
// Ciclo de vida
// ---------------------------------------------------------------------------

ScreenReader::ScreenReader(SettingsManager& settings) : _settings(settings) {}

ScreenReader::~ScreenReader() {
    shutdown();
}

bool ScreenReader::alive(pid_t pid) {
    if (pid <= 0 || kill(pid, 0) != 0) return false;
    // Um processo zumbi ainda responde a kill(pid, 0): confere o estado real
    // em /proc para não considerar vivo um Orca que já terminou.
    std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
    if (!stat.is_open()) return true;  // sem /proc: confia no kill
    std::string content((std::istreambuf_iterator<char>(stat)), std::istreambuf_iterator<char>());
    const auto close = content.rfind(')');
    if (close != std::string::npos && close + 2 < content.size()) {
        return content[close + 2] != 'Z';
    }
    return true;
}

void ScreenReader::reap() {
    if (_orcaPid <= 0) return;
    int status = 0;
    const pid_t r = waitpid(_orcaPid, &status, WNOHANG);
    if (r == _orcaPid || (r == -1 && errno == ECHILD)) _orcaPid = -1;
}

bool ScreenReader::initialise() {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    const std::string rt = runtimeDir();
    std::error_code ec;
    std::filesystem::create_directories(rt + "/log", ec);
    std::filesystem::create_directories(rt + "/speechd/modules", ec);
    std::filesystem::create_directories(rt + "/speechd/log", ec);
    std::filesystem::create_directories(orcaPrefsDir(), ec);

    if (!writeSpeechConfig()) {
        std::cerr << "[Leitor] Aviso: não foi possível gravar a configuração do Speech Dispatcher.\n";
    }
    _lastAppliedSignature = readerSignature(_settings.getSettings());
    writeStatus();
    return ensureDaemon();
}

bool ScreenReader::writeSpeechConfig() {
    const std::string rt = runtimeDir();
    const std::string confDir = rt + "/speechd";
    const std::string modDir = confDir + "/modules";
    std::error_code ec;
    std::filesystem::create_directories(modDir, ec);

    const std::string root = speechRoot();
    _speechdExe = "speech-dispatcher";
    _moduleDir.clear();
    _espeakData.clear();
    _libDir.clear();
    std::string bundledEspeakConf;

    if (!root.empty()) {
        _speechdExe = root + "/bin/speech-dispatcher";
        _moduleDir = root + "/modules";
        // libespeak procura "<ESPEAK_DATA_PATH>/espeak-data"
        _espeakData = root;
        _libDir = root + "/lib";
        bundledEspeakConf = root + "/conf/espeak.conf";
    } else {
        for (const char* dir : {"/usr/lib/speech-dispatcher-modules",
                                "/usr/lib/x86_64-linux-gnu/speech-dispatcher-modules"}) {
            if (std::filesystem::is_directory(dir, ec)) { _moduleDir = dir; break; }
        }
    }

    // espeak.conf: usa a do pacote embutido, a do sistema ou uma mínima
    const std::string espeakConf = modDir + "/espeak.conf";
    bool copied = false;
    if (!bundledEspeakConf.empty() && fileExists(bundledEspeakConf)) {
        copied = std::filesystem::copy_file(bundledEspeakConf, espeakConf,
                                            std::filesystem::copy_options::overwrite_existing, ec);
    }
    if (!copied && fileExists("/etc/speech-dispatcher/modules/espeak.conf")) {
        copied = std::filesystem::copy_file("/etc/speech-dispatcher/modules/espeak.conf", espeakConf,
                                            std::filesystem::copy_options::overwrite_existing, ec);
    }
    if (!copied) {
        writeFileAtomic(espeakConf,
                        "EspeakSoundIconVolume 0\n"
                        "EspeakPunctuationList \"@+_\"\n"
                        "EspeakMinRate 80\n"
                        "EspeakNormalRate 170\n"
                        "EspeakMaxRate 449\n"
                        "EspeakAudioChunkSize 300\n"
                        "EspeakAudioQueueMaxSize 441000\n"
                        "EspeakIndexing 1\n");
    }

    const auto& s = _settings.getSettings();
    std::string module = s.ScreenReaderModule.empty() ? "espeak" : s.ScreenReaderModule;
    if (module != "espeak" && module != "piper") module = "espeak";

    const std::string piperWrapper = root.empty() ? "" : root + "/piper/piper-sd";
    const bool havePiper = fileExists(piperWrapper);
    if (module == "piper" && !havePiper) {
        std::cerr << "[Leitor] Aviso: a voz Piper não está disponível; usando espeak.\n";
        module = "espeak";
    }

    std::ostringstream o;
    o << "# Gerado pela Lupa Linux a cada início (não edite)\n"
      << "LogLevel 2\n"
      << "LogDir \"" << confDir << "/log\"\n"
      << "SocketPath \"" << socketPath() << "\"\n"
      << "DefaultVolume 100\n"
      << "DefaultRate 0\n"
      << "DefaultPitch 0\n"
      << "DefaultLanguage \"pt-BR\"\n"
      << "DefaultVoiceType \"FEMALE1\"\n"
      << "AudioOutputMethod \"pulse\"\n"
      << "AddModule \"espeak\" \"sd_espeak\" \"espeak.conf\"\n";
    if (havePiper) o << "AddModule \"piper\" \"sd_generic\" \"piper.conf\"\n";
    o << "DefaultModule " << module << "\n";

    // Piper: sd_generic chama o script, que sintetiza um WAV temporário e o
    // toca (paplay/pw-play/aplay/play). Nada vai para o stdout: o sd_generic
    // interpreta qualquer linha de saída como resposta de protocolo.
    if (havePiper) {
        std::ostringstream p;
        p << "# Gerado pela Lupa Linux (voz Piper embutida)\n"
          << "GenericExecuteSynth \"" << shellQuote(piperWrapper)
          << " '$VOICE' '$RATE' '$PITCH' '$LANGUAGE' '$DATA'\"\n"
          << "GenericCmdDependency " << shellQuote(piperWrapper) << "\n"
          << "GenericStripPunctChars \"'\"\n"
          << "GenericLanguage \"pt\" \"pt-br\" \"utf-8\"\n"
          << "GenericLanguage \"pt-br\" \"pt-br\" \"utf-8\"\n"
          << "AddVoice \"pt\" \"FEMALE1\" \"cadu\"\n"
          << "AddVoice \"pt\" \"MALE1\" \"cadu\"\n"
          << "AddVoice \"pt-BR\" \"FEMALE1\" \"cadu\"\n"
          << "AddVoice \"pt-BR\" \"MALE1\" \"cadu\"\n";
        writeFileAtomic(modDir + "/piper.conf", p.str());
    }

    return writeFileAtomic(confDir + "/speechd.conf", o.str());
}

bool ScreenReader::ensureDaemon() {
    // Já temos um daemon nosso vivo?
    if (_daemonOwned && alive(_daemonPid) && fileExists(socketPath())) return true;

    // Alguém (outra instância/helper) já subiu um daemon neste socket?
    if (fileExists(socketPath())) {
        std::string out;
        std::vector<std::string> extra = {"SPEECHD_ADDRESS=unix_socket:" + socketPath()};
        if (!_libDir.empty()) extra.push_back("LD_LIBRARY_PATH=" + _libDir);
        if (runCapture({_spdSayExe(), "-O"}, extra, out) && out.find("OUTPUT MODULES") != std::string::npos) {
            _daemonOwned = false;
            _daemonPid = -1;
            return true;
        }
        std::error_code ec;
        std::filesystem::remove(socketPath(), ec);  // socket órfão
    }

    std::vector<std::string> argv = {_speechdExe, "-s", "-S", socketPath(), "-C",
                                     runtimeDir() + "/speechd", "-P", runtimeDir() + "/speechd.pid",
                                     "-t", "0", "-l", "2"};
    if (!_moduleDir.empty()) {
        argv.push_back("-m");
        argv.push_back(_moduleDir);
    }

    std::vector<std::string> env;
    if (!_libDir.empty()) env.push_back("LD_LIBRARY_PATH=" + _libDir);
    if (!_espeakData.empty()) env.push_back("ESPEAK_DATA_PATH=" + _espeakData);

    pid_t pid = -1;
    if (!spawnProcess(argv, env, pid, logPath("speechd.out"))) {
        std::cerr << "[Leitor] Aviso: não foi possível iniciar o Speech Dispatcher (" << _speechdExe << ").\n";
        return false;
    }
    if (!waitForFile(socketPath(), 3000) || !alive(pid)) {
        std::cerr << "[Leitor] Aviso: o Speech Dispatcher não subiu. Veja " << logPath("speechd.out") << "\n";
        if (alive(pid)) kill(pid, SIGTERM);
        return false;
    }
    _daemonPid = pid;
    _daemonOwned = true;
    return true;
}

void ScreenReader::stopDaemon() {
    if (!_daemonOwned || _daemonPid <= 0) {
        _daemonPid = -1;
        _daemonOwned = false;
        return;
    }
    kill(_daemonPid, SIGTERM);
    if (!waitForExit(_daemonPid, 2000)) {
        kill(_daemonPid, SIGKILL);
        waitForExit(_daemonPid, 1000);
    }
    _daemonPid = -1;
    _daemonOwned = false;
    std::error_code ec;
    std::filesystem::remove(socketPath(), ec);
    std::filesystem::remove(runtimeDir() + "/speechd.pid", ec);
}

bool ScreenReader::start() {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    reap();
    if (alive(_orcaPid)) return true;

    if (!ensureDaemon()) return false;
    if (!writeOrcaSettings()) {
        std::cerr << "[Leitor] Aviso: não foi possível gravar o perfil do Orca.\n";
        return false;
    }

    const std::string root = speechRoot();
    std::string orca = "orca";
    if (!root.empty() && fileExists(root + "/bin/orca")) orca = root + "/bin/orca";

    std::vector<std::string> argv = {orca, "-u", orcaPrefsDir(), "--replace"};
    std::vector<std::string> env = {"SPEECHD_ADDRESS=unix_socket:" + socketPath()};
    if (!_libDir.empty()) env.push_back("LD_LIBRARY_PATH=" + _libDir);

    pid_t pid = -1;
    if (!spawnProcess(argv, env, pid, logPath("orca.out"))) {
        std::cerr << "[Leitor] Aviso: não foi possível iniciar o Orca (" << orca << ").\n";
        return false;
    }

    // O Orca pode sair logo no início (perfil inválido, falta de AT-SPI...).
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    if (!alive(pid)) {
        std::cerr << "[Leitor] Aviso: o Orca encerrou logo após iniciar. Veja " << logPath("orca.out") << "\n";
        _orcaPid = -1;
        _lastRunning = false;
        writeStatus();
        return false;
    }

    _orcaPid = pid;
    _lastRunning = true;
    std::cout << "[Leitor] Leitor de tela iniciado (Orca pid " << pid << ").\n";
    writeStatus();
    if (_onRunningChanged) _onRunningChanged();
    return true;
}

void ScreenReader::stop() {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    reap();
    if (_orcaPid <= 0) {
        writeStatus();
        return;
    }
    const pid_t pid = _orcaPid;
    _orcaPid = -1;
    _lastRunning = false;
    if (kill(pid, SIGTERM) == 0) {
        if (!waitForExit(pid, 2500)) {
            kill(pid, SIGKILL);
            waitForExit(pid, 1000);
        }
        std::cout << "[Leitor] Leitor de tela encerrado.\n";
    }
    writeStatus();
    if (_onRunningChanged) _onRunningChanged();
}

void ScreenReader::toggle() {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    reap();
    if (alive(_orcaPid)) stop();
    else start();
}

bool ScreenReader::isRunning() {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    const bool wasRunning = _lastRunning;
    reap();
    const bool running = alive(_orcaPid);
    if (running != wasRunning) {
        _lastRunning = running;
        writeStatus();
    }
    return running;
}

void ScreenReader::applySettings() {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    const std::string signature = readerSignature(_settings.getSettings());
    if (signature == _lastAppliedSignature) return;  // nada do leitor mudou
    _lastAppliedSignature = signature;

    // A voz/módulo ficam na configuração do daemon: recria e reinicia
    writeSpeechConfig();
    if (_daemonOwned) {
        stopDaemon();
        ensureDaemon();
    }
    writeOrcaSettings();
    if (alive(_orcaPid)) {
        std::cout << "[Leitor] Aplicando novas opções (reiniciando o Orca)...\n";
        stop();
        start();
    }
    writeStatus();
}

void ScreenReader::shutdown() {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    stop();
    stopDaemon();
    std::error_code ec;
    std::filesystem::remove(statusPath(), ec);
}

// ---------------------------------------------------------------------------
// Perfil do Orca
// ---------------------------------------------------------------------------

bool ScreenReader::writeOrcaSettings() {
    const auto& s = _settings.getSettings();

    int punctuation = 2;
    if (s.ScreenReaderPunctuation == "none") punctuation = 0;
    else if (s.ScreenReaderPunctuation == "some") punctuation = 1;
    else if (s.ScreenReaderPunctuation == "all") punctuation = 3;
    const int verbosity = (s.ScreenReaderVerbosity == "brief") ? 0 : 1;

    // Converte as escalas da lupa (0–100) para as do Orca (rate 0–99,
    // pitch/gain 0–9). O Orca converte de novo para o Speech Dispatcher.
    const int rate = std::clamp(s.ScreenReaderRate * 99 / 100, 0, 99);
    const int pitch = std::clamp(s.ScreenReaderPitch * 9 / 100, 0, 9);
    const int gain = std::clamp(s.ScreenReaderVolume * 9 / 100, 0, 9);

    std::string dialect;
    const std::string lang = languageForVoice(s.ScreenReaderVoice, dialect);

    std::ostringstream voice;
    voice << "{\"family\": {\"name\": \"" << jsonEscape(s.ScreenReaderVoice) << "\"";
    if (!lang.empty()) voice << ", \"lang\": \"" << lang << "\"";
    if (!dialect.empty()) voice << ", \"dialect\": \"" << dialect << "\"";
    voice << "}, \"rate\": " << rate << ", \"average-pitch\": " << pitch
          << ", \"gain\": " << gain << "}";

    std::ostringstream general;
    general << "\"enableSpeech\": true"
            << ", \"enableKeyEcho\": " << (s.ScreenReaderKeyEcho ? "true" : "false")
            << ", \"enableEchoByCharacter\": " << (s.ScreenReaderEchoByCharacter ? "true" : "false")
            << ", \"enableEchoByWord\": " << (s.ScreenReaderEchoByWord ? "true" : "false")
            << ", \"enableEchoBySentence\": false"
            << ", \"enableModifierKeys\": " << (s.ScreenReaderModifierKeys ? "true" : "false")
            << ", \"enableFunctionKeys\": " << (s.ScreenReaderFunctionKeys ? "true" : "false")
            << ", \"enableNavigationKeys\": " << (s.ScreenReaderNavigationKeys ? "true" : "false")
            << ", \"enablePunctuationKeys\": " << (s.ScreenReaderPunctuationKeys ? "true" : "false")
            << ", \"enableAlphabeticKeys\": true"
            << ", \"enableNumericKeys\": true"
            << ", \"enableSpace\": true"
            << ", \"presentToolTips\": " << (s.ScreenReaderToolTips ? "true" : "false")
            << ", \"verbalizePunctuationStyle\": " << punctuation
            << ", \"speechVerbosityLevel\": " << verbosity
            << ", \"enableMouseReview\": " << (s.ScreenReaderMouseReview ? "true" : "false")
            << ", \"enableSound\": " << (s.ScreenReaderSounds ? "true" : "false")
            << ", \"startingProfile\": [\"Default\", \"default\"]"
            << ", \"profile\": [\"Default\", \"default\"]"
            << ", \"voices\": {\"default\": " << voice.str() << "}";

    const std::string values = general.str();
    std::ostringstream o;
    o << "{\n"
      << "    \"general\": {" << values << "},\n"
      << "    \"profiles\": {\n"
      << "        \"default\": {" << values
      << ", \"pronunciations\": {}, \"keybindings\": {}}\n"
      << "    },\n"
      << "    \"pronunciations\": {},\n"
      << "    \"keybindings\": {}\n"
      << "}\n";

    const std::string dir = orcaPrefsDir();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return writeFileAtomic(dir + "/user-settings.conf", o.str());
}

// ---------------------------------------------------------------------------
// Vozes e teste
// ---------------------------------------------------------------------------

std::string ScreenReader::_spdSayExe() const {
    const std::string root = speechRoot();
    if (!root.empty() && fileExists(root + "/bin/spd-say")) return root + "/bin/spd-say";
    return "spd-say";
}

std::vector<SpeechVoice> ScreenReader::listVoices() {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    std::vector<SpeechVoice> voices;
    if (!ensureDaemon()) return voices;

    std::vector<std::string> env = {"SPEECHD_ADDRESS=unix_socket:" + socketPath()};
    if (!_libDir.empty()) env.push_back("LD_LIBRARY_PATH=" + _libDir);
    if (!_espeakData.empty()) env.push_back("ESPEAK_DATA_PATH=" + _espeakData);

    std::string modulesOut;
    if (!runCapture({_spdSayExe(), "-O"}, env, modulesOut)) return voices;

    std::vector<std::string> modules;
    std::istringstream lines(modulesOut);
    std::string line;
    while (std::getline(lines, line)) {
        line = trim(line);
        if (line.empty() || line.find("OUTPUT MODULES") != std::string::npos) continue;
        modules.push_back(line);
    }

    for (const auto& module : modules) {
        std::string out;
        if (!runCapture({_spdSayExe(), "-o", module, "-L"}, env, out)) continue;
        std::istringstream rows(out);
        while (std::getline(rows, line)) {
            std::istringstream fields(line);
            std::string name, language, variant;
            if (!(fields >> name >> language)) continue;
            if (name == "NAME") continue;
            if (!(fields >> variant)) variant = "none";
            if (name.empty() || language.empty()) continue;
            voices.push_back({name, language, variant, module});
        }
    }
    return voices;
}

bool ScreenReader::speakTest(const std::string& text) {
    std::lock_guard<std::recursive_mutex> lock(_mutex);
    if (!ensureDaemon()) return false;
    const auto& s = _settings.getSettings();

    const int rate = std::clamp(2 * s.ScreenReaderRate - 100, -100, 100);
    const int pitch = std::clamp(2 * s.ScreenReaderPitch - 100, -100, 100);
    const int volume = std::clamp(2 * s.ScreenReaderVolume - 100, -100, 100);

    std::vector<std::string> argv = {_spdSayExe(), "-w"};
    if (!s.ScreenReaderModule.empty()) {
        argv.push_back("-o");
        argv.push_back(s.ScreenReaderModule);
    }
    argv.push_back("-y");
    argv.push_back(s.ScreenReaderVoice);
    const std::string lang = voiceLanguage(s.ScreenReaderVoice);
    if (!lang.empty()) {
        argv.push_back("-l");
        argv.push_back(lang == "pt" ? "pt-BR" : lang);
    }
    argv.push_back("-r");
    argv.push_back(std::to_string(rate));
    argv.push_back("-p");
    argv.push_back(std::to_string(pitch));
    argv.push_back("-i");
    argv.push_back(std::to_string(volume));
    argv.push_back(text);

    std::vector<std::string> env = {"SPEECHD_ADDRESS=unix_socket:" + socketPath()};
    if (!_libDir.empty()) env.push_back("LD_LIBRARY_PATH=" + _libDir);
    if (!_espeakData.empty()) env.push_back("ESPEAK_DATA_PATH=" + _espeakData);

    pid_t pid = -1;
    if (!spawnProcess(argv, env, pid, logPath("spd-say.out"))) return false;
    return waitForExit(pid, 15000);
}

// ---------------------------------------------------------------------------
// Utilidades de processo
// ---------------------------------------------------------------------------

bool ScreenReader::spawnProcess(const std::vector<std::string>& argv,
                                const std::vector<std::string>& extraEnv,
                                pid_t& pidOut, const std::string& logFile) {
    std::vector<std::string> args = argv;
    std::vector<char*> argvp = toArgv(args);
    std::vector<std::string> env = buildEnv(extraEnv);
    std::vector<char*> envp = toArgv(env);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    if (!logFile.empty()) {
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, logFile.c_str(),
                                         O_WRONLY | O_CREAT | O_APPEND, 0644);
        posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    } else {
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    }

    pid_t pid = -1;
    const int rc = posix_spawnp(&pid, argvp[0], &actions, nullptr, argvp.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    if (rc != 0) {
        std::cerr << "[Leitor] Falha ao executar " << argvp[0] << ": " << std::strerror(rc) << "\n";
        return false;
    }
    pidOut = pid;
    return true;
}

void ScreenReader::writeStatus() {
    std::ostringstream o;
    o << "state=" << (alive(_orcaPid) ? "on" : "off") << "\n";
    o << "pid=" << (_orcaPid > 0 ? _orcaPid : 0) << "\n";
    const auto& s = _settings.getSettings();
    o << "voice=" << s.ScreenReaderVoice << "\n";
    writeFileAtomic(statusPath(), o.str());
}

} // namespace LupaLinux
