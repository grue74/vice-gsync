set -eu
if test -x .tools/node/bin/node && test "$(.tools/node/bin/node --version)" = v26.14.0; then exit 0; fi
case "$(uname -s)" in Darwin) os=darwin ;; Linux) os=linux ;; *) exit 1 ;; esac
case "$(uname -m)" in arm64|aarch64) arch=arm64 ;; x86_64) arch=x64 ;; *) exit 1 ;; esac
name="node-v26.14.0-$os-$arch"
base=https://nodejs.org/dist/v26.14.0
mkdir -p .tools
curl -fLsS "$base/$name.tar.gz" -o ".tools/$name.tar.gz"
curl -fLsS "$base/SHASUMS256.txt" -o .tools/SHASUMS256.txt
(cd .tools && shasum -a 256 -c SHASUMS256.txt --ignore-missing)
tar -xzf ".tools/$name.tar.gz" -C .tools
rm -rf .tools/node
mv ".tools/$name" .tools/node
rm ".tools/$name.tar.gz" .tools/SHASUMS256.txt
