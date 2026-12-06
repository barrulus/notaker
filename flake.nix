{
  description = "NoTaker native local-first notebook and journal";
  inputs.nixpkgs.url = "https://channels.nixos.org/nixos-unstable/nixexprs.tar.zst";
  outputs = { self, nixpkgs }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      each = nixpkgs.lib.genAttrs systems;
      dependencies = pkgs: with pkgs; [
        wayland wayland-scanner wayland-protocols libffi glib sysprof fribidi sdbus-cpp_2 libglvnd libxkbcommon freetype harfbuzz fontconfig
        nlohmann_json md4c utf8proc libpng libjpeg_turbo oniguruma
      ];
      formatters = pkgs: with pkgs; [ biome rustfmt zig nixfmt shfmt stylua ruff clang-tools ];
      highlighter = pkgs: pkgs.rustPlatform.buildRustPackage {
        pname = "notaker-highlight";
        version = "0.1.0";
        src = ./src/markdown/syntect;
        cargoLock.lockFile = ./src/markdown/syntect/Cargo.lock;
        nativeBuildInputs = [ pkgs.pkg-config ];
        buildInputs = [ pkgs.oniguruma ];
        installPhase = ''
          mkdir -p $out/lib
          cp target/*/release/libnotaker_highlight.a $out/lib/
        '';
      };
    in {
      packages = each (system: let pkgs = nixpkgs.legacyPackages.${system}; in rec {
        default = pkgs.stdenv.mkDerivation {
          pname = "notaker"; version = "0.1.0"; src = self;
          nativeBuildInputs = with pkgs; [ cmake ninja pkg-config ];
          buildInputs = dependencies pkgs;
          cmakeFlags = [
            "-DNOTAKER_HIGHLIGHT_LIBRARY=${highlighter pkgs}/lib/libnotaker_highlight.a"
            "-DNOTAKER_HIGHLIGHT_SYSTEM_ONIG=ON"
          ];
          nativeCheckInputs = [ pkgs.git ];
          FONTCONFIG_FILE = pkgs.makeFontsConf { fontDirectories = [ pkgs.dejavu_fonts ]; };
          doCheck = true;
          preCheck = ''
            export XDG_CACHE_HOME="$TMPDIR/notaker-cache"
            mkdir -p "$XDG_CACHE_HOME"
            export __EGL_VENDOR_LIBRARY_FILENAMES="${pkgs.mesa}/share/glvnd/egl_vendor.d/50_mesa.json"
            export LIBGL_DRIVERS_PATH="${pkgs.mesa}/lib/dri"
          '';
          checkPhase = ''
            runHook preCheck
            ctest --output-on-failure
            runHook postCheck
          '';
          meta = { license = pkgs.lib.licenses.mit; description = "Native notebook and journal"; mainProgram = "notaker"; platforms = pkgs.lib.platforms.linux; };
        };
        minimal = default;
      });
      devShells = each (system: let pkgs = nixpkgs.legacyPackages.${system}; in {
        default = pkgs.mkShell {
          packages = with pkgs; [ cmake ninja pkg-config gcc gdb python3 weston grim wtype wl-clipboard cargo rustc ];
          buildInputs = dependencies pkgs;
          dontUseCmakeConfigure = true;
          FONTCONFIG_FILE = pkgs.makeFontsConf { fontDirectories = [ pkgs.dejavu_fonts pkgs.noto-fonts-cjk-sans ]; };
          shellHook = ''
            export __EGL_VENDOR_LIBRARY_FILENAMES="${pkgs.mesa}/share/glvnd/egl_vendor.d/50_mesa.json"
            export LIBGL_DRIVERS_PATH="${pkgs.mesa}/lib/dri"
          '';
        };
        formatter-validation = pkgs.mkShell {
          inputsFrom = [ self.devShells.${system}.default ];
          packages = formatters pkgs;
          dontUseCmakeConfigure = true;
        };
        desktop-validation = pkgs.mkShell {
          inputsFrom = [ self.devShells.${system}.formatter-validation ];
          packages = with pkgs; [
            dbus at-spi2-core orca foot niri
            (ibus-with-plugins.override { plugins = [ ibus-engines.libpinyin ]; })
          ];
          FONTCONFIG_FILE = pkgs.makeFontsConf { fontDirectories = [ pkgs.dejavu_fonts pkgs.noto-fonts-cjk-sans ]; };
          NOTAKER_TEST_IBUS = "${pkgs.ibus-with-plugins.override { plugins = [ pkgs.ibus-engines.libpinyin ]; }}";
          NOTAKER_TEST_ATSPI = "${pkgs.at-spi2-core}";
          dontUseCmakeConfigure = true;
        };
      });
    };
}
