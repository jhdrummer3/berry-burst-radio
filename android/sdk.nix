# The Android tools needed to build Berry Burst Radio for Android:
#   cd android && nix-shell sdk.nix --run ./build.sh
let
  pkgs = import <nixpkgs> {
    config = { allowUnfree = true; android_sdk.accept_license = true; };
  };
  android = pkgs.androidenv.composeAndroidPackages {
    platformVersions = [ "35" ];
    buildToolsVersions = [ "35.0.0" ];
    includeEmulator = false;
    includeSystemImages = false;
    includeNDK = true;
    ndkVersions = [ "27.2.12479018" ];
  };
in pkgs.mkShell {
  packages = [ pkgs.python3 pkgs.zip pkgs.jdk17 android.androidsdk ];
  ANDROID_HOME = "${android.androidsdk}/libexec/android-sdk";
  ANDROID_NDK_HOME = "${android.androidsdk}/libexec/android-sdk/ndk/27.2.12479018";
}
