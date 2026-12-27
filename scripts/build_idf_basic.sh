#!/usr/bin/env bash
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../examples/basic"

python -m pip install 'idf-component-manager>=1.5.2,<2'
idf.py build

# Make the CA-mode fixture visible to the app and library translation units.
cp ../keys.h.template main/keys.h
printf '\n#define USE_CA_CERT\n' >> main/keys.h
cp main/keys.h ../../src/keys.h
idf.py -B build-with-keys build
