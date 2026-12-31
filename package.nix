# OpenOrpheus on NixOS and Sona Linux.
#
#   nix-build -E 'with import <nixpkgs> { config.allowUnfree = true; }; callPackage ./package.nix { }'
#
# What it installs:
#   bin/sd_openorpheus            the Speech Dispatcher module (platform/linux)
#   bin/openorpheus-voice-setup   adds the voices to your own Speech Dispatcher
#   bin/openorpheus-settings      the engine's own settings
#   bin/openorpheus-voices        voices of your own, made from the others
#   bin/openorpheus-exceptions    your own pronunciations
#   lib/libopenorpheus.so         the library
#   share/openorpheus             the voices and the languages' rules
# nixos-module.nix adds the voices for everybody on a computer.
#
# License: the code is MIT, but the voices and language data are Orpheus's and
# NOTICE says that nobody here can license them, so the package says "unfree".
{ lib, stdenv, cmake, python3, coreutils }:

stdenv.mkDerivation {
  pname = "openorpheus";
  version = "1.1-unstable-2026-12-24";
  src = lib.cleanSource ./.;

  nativeBuildInputs = [ cmake python3 ];
  cmakeFlags = [ "-DOO_SPEECHD_MODULES=libexec/speech-dispatcher-modules" ];
  doCheck = true;
  OPENORPHEUS_SLOW = "50";               # speed is measured apart, not while a computer builds

  postInstall = ''
    cd $NIX_BUILD_TOP/$sourceRoot
    mkdir -p $out/bin
    ln -s $out/libexec/speech-dispatcher-modules/sd_openorpheus $out/bin/sd_openorpheus
    install -Dm644 nix/openorpheus.conf $out/etc/speech-dispatcher/modules/openorpheus.conf
    install -Dm644 data/NOTICE $out/share/doc/openorpheus/NOTICE-voices
    install -Dm644 languages/NOTICE $out/share/doc/openorpheus/NOTICE-languages
    for f in voice-setup; do
      substitute nix/$f.sh $out/bin/openorpheus-$f \
        --subst-var-by shell ${stdenv.shell} --subst-var out \
        --subst-var-by coreutils ${coreutils} --subst-var-by module openorpheus \
        --subst-var-by command openorpheus --subst-var-by title "OpenOrpheus"
      chmod 755 $out/bin/openorpheus-$f
    done
    mkdir -p $out/share/applications
    substitute nix/voice-setup.desktop $out/share/applications/openorpheus-voice-setup.desktop \
      --subst-var-by command openorpheus --subst-var-by title "OpenOrpheus"
  '';

  passthru.speechdModules = [ "openorpheus" ];

  meta = {
    description = "The Orpheus text-to-speech engine rebuilt in C, with its voices, for Speech Dispatcher";
    homepage = "https://github.com/joshknnd1982/OpenOrpheus";
    license = with lib.licenses; [ mit unfree ];
    platforms = [ "x86_64-linux" ];
  };
}
