#!/usr/bin/env bash
# Build the waste (wst) interpreter on Linux or macOS.
#
#   ./build.sh            build ./wst
#   ./build.sh test       build, then run the test suite
#   ./build.sh install    build, then copy wst to ~/.local/bin
#
set -e
cd "$(dirname "$0")"

# Find a C++ compiler.
CXX_BIN=""
for c in "$CXX" g++ clang++ c++; do
  if [ -n "$c" ] && command -v "$c" >/dev/null 2>&1; then CXX_BIN="$c"; break; fi
done
if [ -z "$CXX_BIN" ]; then
  echo "No C++ compiler found. Please install one:"
  echo "  Ubuntu/Debian:  sudo apt install g++"
  echo "  Fedora:         sudo dnf install gcc-c++"
  echo "  macOS:          xcode-select --install"
  exit 1
fi

echo "Building wst with $CXX_BIN ..."
"$CXX_BIN" -std=c++17 -O2 -Wall -pthread -Isrc \
  src/value.cpp src/lexer.cpp src/parser.cpp src/resolve.cpp src/transaction.cpp src/interpreter.cpp \
  src/builtins.cpp src/terminal.cpp src/system.cpp src/gui.cpp \
  src/codec.cpp src/format.cpp src/main.cpp \
  -o wst
echo "Done. Try:  ./wst examples/hello.wst"

case "$1" in
  test)    ./run_tests.sh ;;
  install)
    mkdir -p "$HOME/.local/bin"
    cp wst "$HOME/.local/bin/wst"
    echo "Installed to $HOME/.local/bin/wst"
    case ":$PATH:" in
      *":$HOME/.local/bin:"*) echo "You can now run:  wst yourprogram.wst" ;;
      *) echo "Add this line to your ~/.bashrc or ~/.zshrc, then restart the terminal:"
         echo '  export PATH="$HOME/.local/bin:$PATH"' ;;
    esac ;;
esac
