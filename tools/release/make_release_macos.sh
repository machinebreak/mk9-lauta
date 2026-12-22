#!/bin/bash
# mk9-lauta (2026-12-21): the macOS release, as tools/linux/make_release_linux.sh makes Linux's: "MK9 by Lauta.app"
# with the game's program (out/mac), what it needs beside it, the players' guide and the licences, and its .zip.
# No game files: the first start's installer makes game_root from the player's own disc image (app/src/mk9_installer.h).
#
#   tools/release/make_release_macos.sh [--zip]          (OUT=out/release/mk9-lauta-macos)
#
# The game keeps everything in its program's folder (game_root, mk9.toml, saves, logs, cache), as on Windows and
# Linux, and an app must not write into itself. So the app's launcher (Contents/MacOS/mk9-lauta) copies the program
# from Contents/Resources/runtime into ~/Library/Application Support/MK9 by Lauta when the app is new or another
# version, and runs it there (MK9_DATA_DIR=<folder> runs it elsewhere, for tests). What the player made there is kept.
#
# --zip also writes mk9-lauta-v<version>-macos-arm64.zip (the app, LEEME/README, AVISO, licencias) and
# mk9-lauta-v<version>-macos-arm64.tar.gz (the runtime's files at the root, for the in-game updater; signed like the
# others: python tools/release/sign_release.py <the .tar.gz>). Nothing is published or uploaded.
#
# The app is ad-hoc signed, not notarized: the first time, macOS asks the player to allow it (README.txt says how).
set -euo pipefail
REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
BUILD=${BUILD:-$REPO/out/mac}
OUT=${OUT:-$REPO/out/release/mk9-lauta-macos}
ZIP=0
[ "${1:-}" = "--zip" ] && ZIP=1
VERSION=$(sed -n 's/^set(MK9_LAUTA_VERSION "\([^"]*\)").*/\1/p' "$REPO/app/CMakeLists.txt" | head -1)
[ -n "$VERSION" ] || { echo "MK9_LAUTA_VERSION not found in app/CMakeLists.txt" >&2; exit 1; }
APP="$OUT/MK9 by Lauta.app"
RUNTIME="$APP/Contents/Resources/runtime"

rm -rf "$OUT"
mkdir -p "$APP/Contents/MacOS" "$RUNTIME/vulkan/lib" "$RUNTIME/vulkan/share/vulkan/icd.d" "$OUT/licencias"

# --- the program ---
for f in mk9 librexruntimerd.dylib vulkan/lib/libvulkan.1.dylib vulkan/lib/libMoltenVK.dylib \
         vulkan/share/vulkan/icd.d/MoltenVK_icd.json gamecontrollerdb.txt; do
  [ -f "$BUILD/$f" ] || { echo "missing from the build: $BUILD/$f" >&2; exit 1; }
  cp -X "$BUILD/$f" "$RUNTIME/$f"
done
# the pipeline list the Mac's own runs made (MoltenVK's pipelines), else Windows' (out/pc), else none
for dir in "$BUILD" "$REPO/out/pc"; do
  if [ -f "$dir/pipeline_list.bin" ]; then cp -X "$dir/pipeline_list.bin" "$RUNTIME/"; break; fi
done
[ -f "$RUNTIME/pipeline_list.bin" ] || echo "warning: no pipeline_list.bin: the first fights build their pipelines as they go"
cp -X "$REPO/app/mk9.toml" "$RUNTIME/"
chmod 755 "$RUNTIME/mk9"
# what the launcher compares: this version and this very program (a new build is copied even at the same version)
echo "$VERSION $(shasum -a 256 "$RUNTIME/mk9" | cut -c1-16)" > "$RUNTIME/app-version.txt"

# --- the launcher ---
cat > "$APP/Contents/MacOS/mk9-lauta" <<'SH'
#!/bin/sh
# MK9 by Lauta: copies the game's program into the player's folder when this app is new or another version, then runs
# it there (the game keeps its files, settings and saves beside its program).
contents=$(cd "$(dirname "$0")/.." && pwd)
runtime="$contents/Resources/runtime"
data=${MK9_DATA_DIR:-"$HOME/Library/Application Support/MK9 by Lauta"}
mkdir -p "$data" || exit 1
if ! cmp -s "$runtime/app-version.txt" "$data/app-version.txt"; then
  for item in mk9 librexruntimerd.dylib vulkan gamecontrollerdb.txt pipeline_list.bin; do
    [ -e "$runtime/$item" ] || continue
    rm -rf "$data/$item"
    ditto --noqtn "$runtime/$item" "$data/$item" || exit 1
  done
  [ -f "$data/mk9.toml" ] || ditto --noqtn "$runtime/mk9.toml" "$data/mk9.toml"
  cp "$runtime/app-version.txt" "$data/app-version.txt"
fi
cd "$data" || exit 1
DYLD_LIBRARY_PATH="$data/vulkan/lib" exec "$data/mk9" "$@"
SH
chmod 755 "$APP/Contents/MacOS/mk9-lauta"

# --- the icon (the port's own, app/icon.jpg) ---
iconset=$(mktemp -d "$REPO/out/iconset.XXXX")/mk9-lauta.iconset
mkdir -p "$iconset"
for size in 16 32 128 256; do
  sips -s format png -z $size $size "$REPO/app/icon.jpg" --out "$iconset/icon_${size}x${size}.png" >/dev/null
  double=$((size * 2))
  [ $double -le 256 ] && sips -s format png -z $double $double "$REPO/app/icon.jpg" \
    --out "$iconset/icon_${size}x${size}@2x.png" >/dev/null
done
mkdir -p "$APP/Contents/Resources"
iconutil -c icns "$iconset" -o "$APP/Contents/Resources/mk9-lauta.icns"
rm -rf "$(dirname "$iconset")"

cat > "$APP/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>es</string>
  <key>CFBundleExecutable</key><string>mk9-lauta</string>
  <key>CFBundleIconFile</key><string>mk9-lauta</string>
  <key>CFBundleIdentifier</key><string>io.github.machinebreak.mk9-lauta</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>MK9 by Lauta</string>
  <key>CFBundleDisplayName</key><string>MK9 by Lauta</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$VERSION</string>
  <key>CFBundleVersion</key><string>$VERSION</string>
  <key>LSMinimumSystemVersion</key><string>15.0</string>
  <key>LSArchitecturePriority</key><array><string>arm64</string></array>
  <key>LSApplicationCategoryType</key><string>public.app-category.games</string>
  <key>NSHighResolutionCapable</key><true/>
</dict>
</plist>
EOF
codesign --force --deep --sign - "$APP" 2>/dev/null || echo "warning: ad-hoc signing failed"

# --- the guide, the notice ---
cat > "$OUT/README.txt" <<EOF
MK9 by Lauta $VERSION for macOS: Mortal Kombat Komplete Edition with online play and rollback
Made by Lauta. Official page (the only official one, free): https://github.com/machinebreak/mk9-lauta

1. Move "MK9 by Lauta.app" to Applications (or anywhere).
2. The app is not notarized by Apple, so macOS blocks it the first time. Open it once, then System Settings >
   Privacy & Security > "MK9 by Lauta was blocked..." > Open Anyway. Or, in Terminal:
       xattr -dr com.apple.quarantine "/Applications/MK9 by Lauta.app"
3. The first time, the installer opens: pick the .iso of your copy of Mortal Kombat Komplete Edition for Xbox 360
   (the European release: En, Fr, De, Es, It, Pt), or the folder you extracted it to (the one with default.xex), or
   drop it on the window. It checks the release and copies the ~7 GB the game uses. Once: later starts go straight in.

The game's files, settings, saves and logs are in ~/Library/Application Support/MK9 by Lauta (in Finder: Go > Go to
Folder). If something fails, send the newest logs/mk9_*.log there on the Discord: https://discord.gg/7hbqkDmKHA

Needs a Mac with Apple silicon (M1 or newer) and macOS 15 or newer. Online plays against Windows and Linux.
F1 opens the online screens, F2 the settings. Quit with Command-Q.
EOF
cat > "$OUT/LEEME.txt" <<EOF
MK9 by Lauta $VERSION para macOS: Mortal Kombat Komplete Edition con online y rollback
Hecho por Lauta. Página oficial (lo único oficial, gratis): https://github.com/machinebreak/mk9-lauta

1. Mové "MK9 by Lauta.app" a Aplicaciones (o donde quieras).
2. La app no está notarizada por Apple: la primera vez macOS la bloquea. Abrila una vez y después Ajustes del Sistema >
   Privacidad y seguridad > "Se bloqueó MK9 by Lauta..." > Abrir igualmente. O en la Terminal:
       xattr -dr com.apple.quarantine "/Applications/MK9 by Lauta.app"
3. La primera vez se abre el instalador: elegí la imagen .iso de tu copia de Mortal Kombat Komplete Edition de Xbox
   360 (la versión europea: En, Fr, De, Es, It, Pt), o la carpeta donde ya la tenés extraída (la que tiene
   default.xex), o arrastrala a la ventana. Se revisa que sea la versión correcta y se copian los ~7 GB que usa el
   juego. Una sola vez: después el juego arranca directo.

Los archivos del juego, la configuración, las partidas guardadas y los logs están en
~/Library/Application Support/MK9 by Lauta (en el Finder: Ir > Ir a la carpeta). Si algo falla, mandá en el Discord el
último logs/mk9_*.log de esa carpeta: https://discord.gg/7hbqkDmKHA

Requisitos: una Mac con Apple silicon (M1 o más nueva) y macOS 15 o más nuevo. El online juega contra Windows y Linux.
F1 abre las pantallas online, F2 las opciones. Para salir: Comando-Q.
EOF
cat > "$OUT/AVISO.txt" <<'EOF'
AVISO

Este programa es un trabajo de fans, gratuito y sin fines de lucro. No está afiliado, asociado, autorizado ni
respaldado por Warner Bros. Games, NetherRealm Studios, Microsoft ni ningún otro dueño de los derechos del juego
original. No incluye ningún archivo del juego: hace falta una copia propia y legítima del juego original de Xbox 360.
Todas las marcas pertenecen a sus dueños.

El código de este programa se distribuye bajo la licencia GNU GPL versión 3 (licencias/mk9-lauta GPL-3.0.txt); las
bibliotecas de terceros, bajo las suyas (carpeta licencias, y los créditos en licencias/THIRD_PARTY_NOTICES.md).
El código fuente: https://github.com/machinebreak/mk9-lauta
EOF

# --- licences: as Linux's ---
lic=$OUT/licencias
cp "$REPO/LICENSE" "$lic/mk9-lauta GPL-3.0.txt"
cp "$REPO/THIRD_PARTY_NOTICES.md" "$lic/"
cp "$REPO/sdk/LICENSE" "$lic/ReXGlue SDK.txt"
cp "$REPO/app/gamecontrollerdb.LICENSE.txt" "$lic/SDL_GameControllerDB.txt"
for dir in "$REPO"/app/thirdparty/*/ "$REPO"/sdk/thirdparty/*/; do
  name=$(basename "$dir")
  for f in "$dir"*; do
    [ -f "$f" ] || continue
    base=$(basename "$f")
    case "$base" in
      LICENSE*|LICENCE*|COPYING*|COPYRIGHT*|NOTICE*|CLDR-LICENSE*) cp "$f" "$lic/$name - ${base%.*}.txt" ;;
    esac
  done
done

echo "$OUT: $(find "$OUT" -type f | wc -l | tr -d ' ') files, $(du -sm "$OUT" | cut -f1) MB"
if [ "$ZIP" = 1 ]; then
  zip=$(dirname "$OUT")/mk9-lauta-v$VERSION-macos-arm64.zip
  rm -f "$zip"
  ditto -c -k --sequesterRsrc --keepParent "$OUT" "$zip"
  echo "$zip: $(du -m "$zip" | cut -f1) MB"
  tgz=$(dirname "$OUT")/mk9-lauta-v$VERSION-macos-arm64.tar.gz
  COPYFILE_DISABLE=1 tar -C "$RUNTIME" -czf "$tgz" --exclude app-version.txt .
  echo "$tgz: $(du -m "$tgz" | cut -f1) MB (for the updater; sign it: python tools/release/sign_release.py ${tgz#$REPO/})"
fi
