#pragma once

#include "LupaSettings.h"
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#include <sys/types.h>

namespace LupaLinux {

// Uma voz oferecida pelo Speech Dispatcher (`spd-say -L`).
struct SpeechVoice {
    std::string name;      // ex.: "brazil", "brazil+female2", "cadu"
    std::string language;  // ex.: "pt-BR"
    std::string variant;   // ex.: "none", "female2"
    std::string module;    // ex.: "espeak", "piper"
};

// Leitor de tela: controla o Orca e um Speech Dispatcher próprio da lupa.
//
// O Orca roda como processo separado, com um perfil gerado pela lupa
// (`user-settings.conf`) e um diretório de preferências próprio. A fala usa um
// daemon do Speech Dispatcher iniciado pela lupa, com socket e configuração
// isolados: não interfere no Speech Dispatcher do sistema nem em outro leitor.
//
// O estado ligado/desligado não é gravado em disco; apenas o autostart é uma
// opção de configuração.
class ScreenReader {
public:
    explicit ScreenReader(SettingsManager& settings);
    ~ScreenReader();

    // Cria os diretórios, grava a configuração do Speech Dispatcher e sobe o
    // daemon de fala (deixa o botão "Testar voz" pronto mesmo com o leitor
    // desligado). Devolve false se a fala não estiver disponível.
    bool initialise();
    // Para o Orca e o daemon de fala.
    void shutdown();

    bool start();
    void stop();
    void toggle();
    bool isRunning();
    // Regrava o perfil do Orca; reinicia o leitor se ele estiver ligado.
    void applySettings();

    // Vozes disponíveis (requer o daemon de fala).
    std::vector<SpeechVoice> listVoices();
    // Fala um texto de teste com a voz/velocidade/tom/volume configurados.
    bool speakTest(const std::string& text = "Esta é a voz do leitor de tela da Lupa Linux.");

    void setRunningChangedCallback(std::function<void()> callback) {
        _onRunningChanged = std::move(callback);
    }

    // Caminhos usados também pela interface e pelos comandos de linha
    static std::string runtimeDir();
    static std::string socketPath();
    static std::string statusPath();
    // Pasta "leitor" ao lado do executável (AppImage), se existir.
    static std::string speechRoot();

private:
    bool ensureDaemon();
    void stopDaemon();
    bool writeSpeechConfig();
    bool writeOrcaSettings();
    bool spawnProcess(const std::vector<std::string>& argv,
                      const std::vector<std::string>& extraEnv,
                      pid_t& pidOut, const std::string& logPath);
    void writeStatus();
    bool alive(pid_t pid);
    void reap();
    std::string orcaPrefsDir() const;
    std::string logPath(const std::string& name) const;
    std::string voiceLanguage(const std::string& voice) const;
    std::string _spdSayExe() const;

    SettingsManager& _settings;
    std::recursive_mutex _mutex;
    pid_t _orcaPid = -1;
    pid_t _daemonPid = -1;
    bool _daemonOwned = false;
    bool _lastRunning = false;
    std::string _speechdExe = "speech-dispatcher";
    std::string _moduleDir;
    std::string _espeakData;
    std::string _libDir;
    std::string _lastAppliedSignature;
    std::function<void()> _onRunningChanged;
};

} // namespace LupaLinux
