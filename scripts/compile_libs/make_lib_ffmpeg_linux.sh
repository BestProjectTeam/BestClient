#!/bin/bash
set -euo pipefail

PREFIX="$(realpath -m -- "${1:?Usage: $0 <install directory>}")"
VERSION=7.1.6
SHA256=d1406dea139dba8b99409d78222272fe25fe30cc5dad7e11c70874f45e4ed17f
ARCHIVE="ffmpeg-${VERSION}.tar.xz"
X264_LIBRARY="$(pkg-config --variable=libdir x264)/libx264.a"
test -f "${X264_LIBRARY}"

BUILD_DIR="$(mktemp -d)"
trap 'rm -rf -- "${BUILD_DIR}"' EXIT
cd "${BUILD_DIR}"
curl --fail --silent --show-error --location --retry 3 "https://ffmpeg.org/releases/${ARCHIVE}" -o "${ARCHIVE}"
printf '%s  %s\n' "${SHA256}" "${ARCHIVE}" | sha256sum --check
tar -xf "${ARCHIVE}"
cd "ffmpeg-${VERSION}"
./configure \
	--prefix="${PREFIX}" --libdir="${PREFIX}/lib" \
	--disable-all --disable-autodetect --enable-static --enable-pic \
	--enable-avcodec --enable-avformat --enable-swresample --enable-swscale \
	--enable-gpl --enable-libx264 --pkg-config-flags=--static \
	--enable-encoder=libx264,aac --enable-muxer=mp4,mov --enable-protocol=file \
	--enable-demuxer=gif --enable-parser=gif --enable-decoder=gif
for COMPONENT in DEMUXER PARSER DECODER; do
	grep -qx "#define CONFIG_GIF_${COMPONENT} 1" config_components.h
done
make -j"$(nproc)"
make install
install -m 644 "${X264_LIBRARY}" "${PREFIX}/lib/libx264.a"
