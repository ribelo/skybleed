{
  description = "skybleed: Blood-native verified desktop execution layer over argos, niri, bleed, and decision models";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
    blood-nix.url = "github:sakompella/blood.nix";
    blood-nix.inputs.blood-nightly.url = "github:anomalyco/blood/dev";
    blood-src = {
      url = "github:anomalyco/blood/v0.0.24";
      flake = false;
    };
    bwl-src = {
      url = "github:ribelo/bwl";
      flake = false;
    };
  };

  nixConfig = {
    extra-substituters = [ "https://sakompella.cachix.org" ];
    extra-trusted-public-keys = [
      "sakompella.cachix.org-1:OjPugcb7pcTP4SjrmPXLV1TdP8v6XvoetfHnigyDtiA="
    ];
  };

  outputs =
    {
      self,
      nixpkgs,
      blood-nix,
      blood-src,
      bwl-src,
      ...
    }:
    let
      system = "x86_64-linux";
      pkgs = import nixpkgs { inherit system; };
      blood = blood-nix.packages.${system}.blood-nightly;
      skybleedPkg = pkgs.clangStdenv.mkDerivation {
        pname = "skybleed";
        version = "0.2.0";
        src = pkgs.lib.cleanSourceWith {
          src = self;
          filter = path: type:
            let base = baseNameOf path; in
            base != "skybleed_win" && base != "skybleed_macos" &&
            base != ".reference" && base != ".blood" && base != "result" && !(pkgs.lib.hasSuffix ".log" base);
        };

        hardeningDisable = [ "fortify" ];

        nativeBuildInputs = [
          blood
        ];

        BLOOD_CC = "${pkgs.clangStdenv.cc}/bin/clang";

        buildPhase = ''
          runHook preBuild
          export HOME="$TMPDIR/home"
          export XDG_CACHE_HOME="$TMPDIR/cache"
          mkdir -p "$HOME" "$XDG_CACHE_HOME" "$TMPDIR/ws"

          cp -r . "$TMPDIR/ws/skybleed"
          cp -r "${bwl-src}" "$TMPDIR/ws/bwl"
          chmod -R u+w "$TMPDIR/ws/bwl"
          cp -r "${blood-src}/pkg" "$TMPDIR/ws/pkg"
          chmod -R u+w "$TMPDIR/ws/pkg"

          cat > "$TMPDIR/ws/workspace.blood" <<'WS'
Workspace {
    members: [
        "skybleed/pkg/skybleed_core"
        "skybleed/pkg/skybleed_linux"
        "skybleed/vendor/psychoscript"
        "bwl"
        "pkg/html"
        "pkg/http"
        "pkg/image"
        "pkg/jsonrpc"
        "pkg/mcp"
        "pkg/mcp/stdio"
        "pkg/regex"
        "pkg/schedule"
        "pkg/tls"
        "pkg/tls/io"
        "pkg/verify"
        "pkg/xml"
    ]
WS
          # Blood accepts transitive grants only at the workspace root: reuse the repository's own.
          sed -n '/^    grants: \[/,/^    \]/p' "$TMPDIR/ws/skybleed/workspace.blood" >> "$TMPDIR/ws/workspace.blood"
          echo '}' >> "$TMPDIR/ws/workspace.blood"

          rewrite_pkg() {
            local file="$1"
            local prefix="$2"
            sed -i \
              -e 's|Dep { name: "html", source: \.Blood|Dep { name: "html", source: .Path { path: "'"$prefix"'pkg/html" }|g' \
              -e 's|Dep { name: "http", source: \.Blood|Dep { name: "http", source: .Path { path: "'"$prefix"'pkg/http" }|g' \
              -e 's|Dep { name: "image", source: \.Blood|Dep { name: "image", source: .Path { path: "'"$prefix"'pkg/image" }|g' \
              -e 's|Dep { name: "jsonrpc", source: \.Blood|Dep { name: "jsonrpc", source: .Path { path: "'"$prefix"'pkg/jsonrpc" }|g' \
              -e 's|Dep { name: "mcp", source: \.Blood|Dep { name: "mcp", source: .Path { path: "'"$prefix"'pkg/mcp" }|g' \
              -e 's|Dep { name: "mcp\.stdio", source: \.Blood|Dep { name: "mcp.stdio", source: .Path { path: "'"$prefix"'pkg/mcp/stdio" }|g' \
              -e 's|Dep { name: "regex", source: \.Blood|Dep { name: "regex", source: .Path { path: "'"$prefix"'pkg/regex" }|g' \
              -e 's|Dep { name: "schedule", source: \.Blood|Dep { name: "schedule", source: .Path { path: "'"$prefix"'pkg/schedule" }|g' \
              -e 's|Dep { name: "tls", source: \.Blood|Dep { name: "tls", source: .Path { path: "'"$prefix"'pkg/tls" }|g' \
              -e 's|Dep { name: "tls\.io", source: \.Blood|Dep { name: "tls.io", source: .Path { path: "'"$prefix"'pkg/tls/io" }|g' \
              -e 's|Dep { name: "verify", source: \.Blood|Dep { name: "verify", source: .Path { path: "'"$prefix"'pkg/verify" }|g' \
              -e 's|Dep { name: "xml", source: \.Blood|Dep { name: "xml", source: .Path { path: "'"$prefix"'pkg/xml" }|g' \
              -e 's|source: \.Git { url: "https://github.com/ribelo/bwl", branch: "main" }|source: .Path { path: "'"$prefix"'bwl" }|g' \
              "$file"
          }

          rewrite_pkg "$TMPDIR/ws/skybleed/pkg/skybleed_core/package.blood" "../../../"
          rewrite_pkg "$TMPDIR/ws/skybleed/pkg/skybleed_linux/package.blood" "../../../"
          rewrite_pkg "$TMPDIR/ws/skybleed/vendor/psychoscript/package.blood" "../../../"
          rewrite_pkg "$TMPDIR/ws/bwl/package.blood" "../"
          rewrite_pkg "$TMPDIR/ws/pkg/http/package.blood" "../../"
          rewrite_pkg "$TMPDIR/ws/pkg/mcp/package.blood" "../../"
          rewrite_pkg "$TMPDIR/ws/pkg/mcp/stdio/package.blood" "../../../"
          rewrite_pkg "$TMPDIR/ws/pkg/tls/io/package.blood" "../../../"
          rm -f "$TMPDIR/ws/skybleed/workspace.blood" "$TMPDIR/ws/skybleed/package.lock" "$TMPDIR/ws/bwl/package.lock"

          (cd "$TMPDIR/ws/skybleed/pkg/skybleed_linux" && blood build --opt 3 skybleed.main -o "$TMPDIR/ws/skybleed/skybleed")
          cp "$TMPDIR/ws/skybleed/skybleed" ./skybleed
          runHook postBuild
        '';

        installPhase = ''
          runHook preInstall
          mkdir -p "$out/bin"
          cp skybleed "$out/bin/skybleed"
          chmod +x "$out/bin/skybleed"
          runHook postInstall
        '';

        meta = {
          description = "Pure-Blood verified desktop reflex executor over argos, niri, and bleed";
          license = pkgs.lib.licenses.mit;
          platforms = [ "x86_64-linux" ];
          mainProgram = "skybleed";
        };
      };
    in
    {
      packages.${system} = {
        skybleed = skybleedPkg;
        default = skybleedPkg;
      };

      devShells.${system}.default = pkgs.mkShellNoCC {
        hardeningDisable = [ "fortify" ];
        packages = [
          blood
          pkgs.clang
        ];
      };
    };
}
