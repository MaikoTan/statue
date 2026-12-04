{
  description = "Statue - Snipaste-like screenshot and pin tool for NixOS/Wayland (KWin)";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
    flake-utils.url = "github:numtide/flake-utils";
  };

  outputs = { self, nixpkgs, flake-utils }:
    let
      systemOutputs = flake-utils.lib.eachDefaultSystem (system:
      let
        pkgs = nixpkgs.legacyPackages.${system};

        # 显式提供 Tesseract 英文与简体中文识别模型
        engTrainedData = pkgs.fetchurl {
          url = "https://raw.githubusercontent.com/tesseract-ocr/tessdata_fast/4.1.0/eng.traineddata";
          sha256 = "1ckhf515c98ka8dcqfy80scz2hmm5j8w6gv8g5474jbp5ayj4hvx";
        };
        chiSimTrainedData = pkgs.fetchurl {
          url = "https://raw.githubusercontent.com/tesseract-ocr/tessdata_fast/4.1.0/chi_sim.traineddata";
          sha256 = "0c7pw50k2svbszl89rbjj5k88ngh93lb97gk4a2ns78yvgqbdz55";
        };
        tessdataDir = pkgs.runCommand "statue-tessdata" { } ''
          mkdir -p "$out/share/tessdata"
          ln -s "${engTrainedData}" "$out/share/tessdata/eng.traineddata"
          ln -s "${chiSimTrainedData}" "$out/share/tessdata/chi_sim.traineddata"
        '';

        runtimeTools = [
          pkgs.tesseract
          pkgs.wl-clipboard
        ];

        buildLibs = with pkgs; [
          gtkmm4
          gtk4-layer-shell
          librsvg
          cairo
          pango
          wayland
          kdePackages.plasma-wayland-protocols
          # AT-SPI 元素边界查询（P2 实验特性，默认关闭）
          at-spi2-core
          nlohmann_json
        ];
      in
      {
        packages.default = pkgs.stdenv.mkDerivation {
          pname = "statue";
          version = "0.1.0";
          src = ./.;

          nativeBuildInputs = with pkgs; [
            cmake
            ninja
            pkg-config
            gettext
            wayland-scanner
            wrapGAppsHook4
            makeWrapper
          ];

          buildInputs = buildLibs ++ [ pkgs.catch2_3 ];

          doCheck = true;
          checkPhase = ''
            runHook preCheck
            ctest --output-on-failure
            runHook postCheck
          '';

          postFixup = ''
            wrapProgram "$out/bin/statue" \
              --prefix PATH : "${pkgs.lib.makeBinPath runtimeTools}" \
              --set TESSDATA_PREFIX "${tessdataDir}/share/tessdata"
          '';

          meta = with pkgs.lib; {
            description = "Snipaste-like screenshot and pin tool for Wayland/KWin";
            license = licenses.mit;
            platforms = platforms.linux;
            mainProgram = "statue";
          };
        };

        devShells.default = pkgs.mkShell {
          nativeBuildInputs = with pkgs; [
            cmake
            ninja
            pkg-config
            gettext
            wayland-scanner
            gcc
            gdb
          ];

          buildInputs = buildLibs ++ [ pkgs.catch2_3 ] ++ runtimeTools;

          shellHook = ''
            export TESSDATA_PREFIX="${tessdataDir}/share/tessdata"
          '';
        };
      });
    in
    systemOutputs // {
      nixosModules.default = import ./nix/nixos-module.nix self;
      homeManagerModules.default = import ./nix/home-module.nix self;
    };
}
