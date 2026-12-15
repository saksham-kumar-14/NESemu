{
  description = "Development environment for C++ NES Emulator";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixpkgs-unstable";
  };

  outputs = { self, nixpkgs }:
    let
      system = "aarch64-darwin";
      pkgs = nixpkgs.legacyPackages.${system};
    in
    {
      devShells.${system} = {
        # Native build: `nix develop` then ./build.sh
        default = pkgs.mkShell {
          name = "NESemu";

          nativeBuildInputs = with pkgs; [
            cmake
            gnumake
            pkg-config
            llvmPackages_18.clang
          ];

          buildInputs = with pkgs; [
            SDL2
            SDL2_image
            SDL2_ttf
            libiconv
          ];
        };

        # Browser build (web/): `nix develop .#web -c web/build.sh`
        web = pkgs.mkShell {
          name = "NESemu-web";
          packages = with pkgs; [
            emscripten
            nodejs
            python3
          ];
        };
      };
    };
}
