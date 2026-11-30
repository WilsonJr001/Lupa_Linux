#!/bin/bash
# Baixa (uma vez) os arquivos necessários para embutir a voz Piper "cadu".
#
# A Revisão do modelo é fixa de propósito: versões recentes do arquivo .json
# usam fonemas multi-codepoint (ex.: "aɪ") que o Piper 2023.11.14-2 não aceita
# ("Phonemes must be one codepoint"). A revisão 1b182b3 (2025-04-28) é a última
# compatível com o binário embarcado e já gera WAV corretamente em pt-BR.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEST="$ROOT/build/assets/piper"
PIPER_URL="https://github.com/rhasspy/piper/releases/download/2023.11.14-2/piper_linux_x86_64.tar.gz"
VOICE_REV="1b182b342fcce87f72d0e4fdf88131e5144f62d8"
VOICE_BASE="https://huggingface.co/rhasspy/piper-voices/resolve/${VOICE_REV}/pt/pt_BR/cadu/medium/pt_BR-cadu-medium.onnx"

mkdir -p "$DEST"

if [ ! -x "$DEST/piper" ]; then
    echo "Baixando Piper 2023.11.14-2..."
    curl -sSLf -o "$DEST/piper.tar.gz" "$PIPER_URL"
    rm -rf "$DEST/piper-tmp"
    mkdir -p "$DEST/piper-tmp"
    tar xzf "$DEST/piper.tar.gz" -C "$DEST/piper-tmp" --strip-components=1
    cp -a "$DEST/piper-tmp/." "$DEST/"
    rm -rf "$DEST/piper-tmp" "$DEST/piper.tar.gz"
fi

if [ ! -s "$DEST/cadu.onnx" ]; then
    echo "Baixando voz cadu (pt-BR, CC0)..."
    curl -sSLf -o "$DEST/cadu.onnx" "${VOICE_BASE}?download=true"
fi
if [ ! -s "$DEST/cadu.onnx.json" ]; then
    curl -sSLf -o "$DEST/cadu.onnx.json" "${VOICE_BASE}.json?download=true"
fi

echo "Assets Piper prontos em $DEST"
du -sh "$DEST"
