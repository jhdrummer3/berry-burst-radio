#!/usr/bin/env bash
# Compiles the shared core and the Android layer into libberryburstradio.so for each phone type.
# Run inside nix-shell sdk.nix (it sets ANDROID_NDK_HOME). Objects are kept in build/obj, so a
# second build only compiles what changed.
set -euo pipefail
cd "$(dirname "$0")"
TC=$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin
API=26
ABIS=${ABIS:-"arm64-v8a armeabi-v7a x86_64"}
SRC=$(ls ../core/*.cpp jni/*.cpp)
for abi in $ABIS; do
  case $abi in
    arm64-v8a) T=aarch64-linux-android ;;
    armeabi-v7a) T=armv7a-linux-androideabi ;;
    x86_64) T=x86_64-linux-android ;;
  esac
  CXX="$TC/clang++ --target=$T$API"
  OBJ=build/obj/$abi; mkdir -p "$OBJ" build/lib/$abi
  FLAGS="-std=c++17 -O2 -D__ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__ -Werror=unguarded-availability -fPIC -fvisibility=hidden -ffunction-sections -fdata-sections -I../core -Ijni -Wall -Wno-unused-parameter"
  export CXX FLAGS OBJ
  printf '%s\n' $SRC | xargs -P "$(nproc)" -I{} sh -c '
    o="$OBJ/$(echo "{}" | sed "s|^\.\./||" | tr / _ | sed "s/\.cpp$/.o/")"
    if [ ! -f "$o" ] || [ "{}" -nt "$o" ] || [ -n "$(find ../core jni -name "*.h" -newer "$o" | head -1)" ]; then
      $CXX $FLAGS -c "{}" -o "$o" || exit 255
    fi'
  $CXX -shared -o build/lib/$abi/libberryburstradio.so "$OBJ"/*.o -static-libstdc++ \
    -Wl,--gc-sections -Wl,--no-undefined -Wl,-z,max-page-size=16384 -s -lmediandk -laaudio -llog -landroid
  echo "Built build/lib/$abi/libberryburstradio.so ($(du -h build/lib/$abi/libberryburstradio.so | cut -f1))"
done
