#!/bin/sh
# Builds dist/LEGO-Ninjago-Tournament-NextUI-h700.zip (extract to the root of the NextUI SD card)
set -e
cd "$(dirname "$0")/.."
VERSION=$(git describe --tags --always 2>/dev/null || echo dev)
STAGE=build/stage
PAK="$STAGE/Tools/h700/LEGO Ninjago.pak"
rm -rf "$STAGE"
mkdir -p "$PAK/libs" "$STAGE/Tools/h700/.media"
cp build/arm/ninjago "$PAK/"
cp packaging/nextui/pak/launch.sh packaging/nextui/pak/ninjago.cfg packaging/nextui/pak/README.txt "$PAK/"
cp packaging/nextui/libs/* "$PAK/libs/"
cp THIRD_PARTY.md LICENSE "$PAK/"
cp "packaging/nextui/media/LEGO Ninjago.png" "$STAGE/Tools/h700/.media/"
sed -i "s/@VERSION@/$VERSION/" "$PAK/launch.sh"
chmod +x "$PAK/launch.sh" "$PAK/ninjago"
mkdir -p dist
rm -f dist/LEGO-Ninjago-Tournament-NextUI-h700.zip
(cd "$STAGE" && zip -qr ../../dist/LEGO-Ninjago-Tournament-NextUI-h700.zip Tools)
echo "dist/LEGO-Ninjago-Tournament-NextUI-h700.zip ($VERSION)"
