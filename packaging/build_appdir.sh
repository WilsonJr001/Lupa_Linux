#!/bin/bash
# Monta o AppDir da Lupa Linux com o leitor de tela embutido:
#   - Speech Dispatcher + módulos (espeak, generic, dummy) e espeak-data;
#   - Orca com Python, PyGObject, typelibs e pacotes Python próprios;
#   - Piper com a voz cadu (pt-BR, CC0);
#   - licenças e oferta de código-fonte dos componentes GPL/LGPL.
#
# Os serviços do sistema (X11, AT-SPI/D-Bus, PulseAudio/PipeWire e plugins de
# áudio do Speech Dispatcher) continuam sendo usados do host — não há como
# empacotar servidores de áudio/acessibilidade dentro de um AppImage.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
APPDIR="$ROOT/build/AppDir"
BIN="$APPDIR/usr/bin"
LEITOR="$BIN/leitor"
ASSETS="$ROOT/build/assets/piper"

PYTHON_VERSION="$(python3 -c 'import sys; print("%d.%d" % sys.version_info[:2])')"
DEPS=(
    /usr/bin/speech-dispatcher
    /usr/bin/spd-say
    /usr/lib/speech-dispatcher-modules/sd_espeak
    /usr/lib/speech-dispatcher-modules/sd_generic
    /usr/lib/speech-dispatcher-modules/sd_dummy
    /usr/bin/python3.13
    /usr/lib/python3/dist-packages/gi/_gi.cpython-*.so
    /usr/lib/python3/dist-packages/_dbus_bindings.cpython-*.so
    /usr/lib/python3/dist-packages/_dbus_glib_bindings.cpython-*.so
    /usr/lib/python3/dist-packages/brlapi.cpython-*.so
)

echo "== Preparando AppDir em $APPDIR"
rm -rf "$APPDIR"
mkdir -p "$BIN/ui" "$LEITOR/bin" "$LEITOR/lib" "$LEITOR/modules" "$LEITOR/conf" \
         "$LEITOR/espeak-data" "$LEITOR/piper" "$LEITOR/python/bin" \
         "$LEITOR/python/lib/python3/dist-packages" "$LEITOR/python/lib/girepository-1.0" \
         "$LEITOR/python/share/locale"

cp "$ROOT/lupa_linux" "$BIN/lupa_linux"
cp "$ROOT/ui/lupa_linux_ui.py" "$ROOT/ui/config_file.py" "$ROOT/ui/lupa_linux.png" "$BIN/ui/"
cp "$ROOT/packaging/lupa_linux.desktop" "$APPDIR/lupa_linux.desktop"
cp "$ROOT/ui/lupa_linux.png" "$APPDIR/lupa_linux.png"

# --- Speech Dispatcher ------------------------------------------------------
cp /usr/bin/speech-dispatcher /usr/bin/spd-say "$LEITOR/bin/"
cp /usr/lib/speech-dispatcher-modules/sd_espeak \
   /usr/lib/speech-dispatcher-modules/sd_generic \
   /usr/lib/speech-dispatcher-modules/sd_dummy "$LEITOR/modules/"
cp /etc/speech-dispatcher/modules/espeak.conf "$LEITOR/conf/"
cp -a /usr/lib/x86_64-linux-gnu/espeak-data/. "$LEITOR/espeak-data/"

# --- Piper (voz cadu) -------------------------------------------------------
if [ ! -s "$ASSETS/cadu.onnx" ]; then
    "$ROOT/packaging/download_piper.sh"
fi
cp -a "$ASSETS/." "$LEITOR/piper/"
cp "$ASSETS/cadu.onnx" "$ASSETS/cadu.onnx.json" "$LEITOR/piper/"
cp "$ROOT/packaging/piper-sd" "$LEITOR/piper/piper-sd"
chmod +x "$LEITOR/piper/piper" "$LEITOR/piper/piper-sd"

# --- Python privado + PyGObject ---------------------------------------------
cp /usr/bin/python3.13 "$LEITOR/python/bin/python3.13"
cp -a "/usr/lib/python3.13/." "$LEITOR/python/lib/python3.13/"
# Remove o que o Orca nunca usa (mantém ~20 MB em vez de 28 MB).
rm -rf "$LEITOR/python/lib/python3.13/test" \
       "$LEITOR/python/lib/python3.13/idlelib" \
       "$LEITOR/python/lib/python3.13/tkinter" \
       "$LEITOR/python/lib/python3.13/turtledemo" \
       "$LEITOR/python/lib/python3.13/ensurepip"

# Pacotes Python usados pelo Orca (gi, dbus-python, brlapi, o próprio Orca).
PKGS="$LEITOR/python/lib/python3/dist-packages"
cp -a /usr/lib/python3/dist-packages/gi "$PKGS/gi"
cp -a /usr/lib/python3/dist-packages/dbus "$PKGS/dbus"
# speechd é a API Python que o Orca usa para falar (respeita SPEECHD_ADDRESS).
cp -a /usr/lib/python3/dist-packages/speechd "$PKGS/speechd"
cp -a /usr/lib/python3/dist-packages/orca "$PKGS/orca"
cp -a /usr/lib/python3/dist-packages/_dbus_bindings.cpython-*.so \
      /usr/lib/python3/dist-packages/_dbus_glib_bindings.cpython-*.so \
      /usr/lib/python3/dist-packages/brlapi.cpython-*.so "$PKGS/"
find "$PKGS" -name '__pycache__' -type d -prune -exec rm -rf {} +

# Typelibs necessárias ao Orca (Atspi, Gtk-3 e suas dependências). Copiar a
# pasta inteira traria WebKit/GTK4 e centenas de MB que o leitor nunca usa.
TYPELIBS=(
    Atspi-2.0 Atk-1.0 cairo-1.0 DBus-1.0 DBusGLib-1.0 Gdk-3.0 GdkPixbuf-2.0
    GdkX11-3.0 Gio-2.0 GIRepository-2.0 GLib-2.0 GLibUnix-2.0 GModule-2.0
    GObject-2.0 Gtk-3.0 Pango-1.0 PangoCairo-1.0 PangoFc-1.0 PangoFT2-1.0
    PangoXft-1.0 HarfBuzz-0.0 freetype2-2.0 fontconfig-2.0
)
for tl in "${TYPELIBS[@]}"; do
    src="/usr/lib/x86_64-linux-gnu/girepository-1.0/$tl.typelib"
    [ -f "$src" ] && cp "$src" "$LEITOR/python/lib/girepository-1.0/"
done

# Dados e traduções do Orca, resolvidos via sys.prefix do Python privado.
cp -a /usr/share/orca "$LEITOR/python/share/orca"
for lang in pt pt_BR; do
    mo="/usr/share/locale/$lang/LC_MESSAGES/orca.mo"
    if [ -f "$mo" ]; then
        mkdir -p "$LEITOR/python/share/locale/$lang/LC_MESSAGES"
        cp "$mo" "$LEITOR/python/share/locale/$lang/LC_MESSAGES/"
    fi
done

# Script do Orca: sem os caminhos fixos de /usr (o AppImage é montado num
# diretório temporário que muda a cada execução).
sed -e '1s|^#!.*|#!/usr/bin/env python3|' \
    -e "s|^sys.prefix = '/usr'|# sys.prefix vem do Python embutido|" \
    -e "s|^sys.path.insert(1, '/usr/lib/python3/dist-packages')|# sys.path vem do wrapper do AppImage|" \
    /usr/bin/orca > "$LEITOR/orca_main.py"
chmod +x "$LEITOR/orca_main.py"

cat > "$LEITOR/bin/orca" <<'EOF'
#!/bin/sh
# Inicia o Orca com o Python, os módulos e as typelibs embutidos.
HERE=$(dirname "$(readlink -f "$0")")
ROOT=$(dirname "$HERE")
PY="$ROOT/python"
export PYTHONHOME="$PY"
export PYTHONPATH="$PY/lib/python3.13:$PY/lib/python3/dist-packages"
export GI_TYPELIB_PATH="$PY/lib/girepository-1.0"
export LD_LIBRARY_PATH="$ROOT/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export ESPEAK_DATA_PATH="$ROOT"
exec "$PY/bin/python3.13" "$ROOT/orca_main.py" "$@"
EOF
chmod +x "$LEITOR/bin/orca"

# --- Bibliotecas compartilhadas ---------------------------------------------
# Copia o fecho de dependências dos binários/módulos embutidos. A libc, a
# libm, o loader e as bibliotecas C++ básicas ficam do sistema (são ABI-sensitive
# e já existem em qualquer distro onde o AppImage roda).
declare -A SEEN=()
copy_libs() {
    local target lib base real
    for target in "$@"; do
        [ -e "$target" ] || continue
        while IFS= read -r lib; do
            [ -f "$lib" ] || continue
            base="$(basename "$lib")"
            case "$base" in
                libc.so.6|libm.so.6|libpthread.so.0|libdl.so.2|librt.so.1|\
                libgcc_s.so.1|libstdc++.so.6|ld-linux-x86-64.so.2|linux-vdso.so.1) continue ;;
            esac
            real="$(readlink -f "$lib")"
            if [ -n "${SEEN[$base]:-}" ]; then continue; fi
            SEEN[$base]=1
            cp -L "$real" "$LEITOR/lib/$base"
            copy_libs "$real"
        done < <(ldd "$target" 2>/dev/null | grep '=>' | awk '{print $3}')
    done
}

readarray -t EXPANDED < <(printf '%s\n' "${DEPS[@]}" | while read -r pattern; do compgen -G "$pattern" || true; done)
copy_libs "${EXPANDED[@]}"
# Bibliotecas exigidas pelas typelibs (Gtk-3, Atspi, DBus, ...): resolvidas
# pelos sonames encontrados nos próprios arquivos .typelib.
readarray -t TYPELIB_SONAMES < <(grep -rhoaE 'lib[A-Za-z0-9_.+-]+\.so\.[0-9][A-Za-z0-9_.+-]*' \
    "$LEITOR/python/lib/girepository-1.0" | sort -u)
LDCONFIG_MAP="$(ldconfig -p)"
for soname in "${TYPELIB_SONAMES[@]}"; do
    path="$(printf '%s\n' "$LDCONFIG_MAP" | awk -v n="$soname" '$1 == n && !seen { print $NF; seen = 1 }')"
    if [ -n "$path" ] && [ -f "$path" ]; then copy_libs "$path"; fi
done

# --- Licenças e oferta de código-fonte --------------------------------------
LIC="$APPDIR/LICENSES"
mkdir -p "$LIC"
cp "$ROOT/LICENSE" "$LIC/LupaLinux-MIT.txt"
for name in GPL-2 GPL-3 LGPL-2.1 LGPL-3 Apache-2.0 CC0-1.0; do
    if [ -f "/usr/share/common-licenses/$name" ]; then
        cp "/usr/share/common-licenses/$name" "$LIC/$name.txt"
    fi
done
cp "$ROOT/packaging/SOURCE_OFFER.txt" "$APPDIR/SOURCE_OFFER.txt"
cp "$ROOT/README.md" "$APPDIR/README.txt"

# --- Interface --------------------------------------------------------------
cp "$ROOT/packaging/AppRun" "$APPDIR/AppRun"
chmod +x "$APPDIR/AppRun"

echo "AppDir pronto: $APPDIR"
du -sh "$APPDIR" "$LEITOR" "$LEITOR/python" "$LEITOR/piper" "$LEITOR/lib"
