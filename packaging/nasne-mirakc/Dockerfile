# nasne-mirakc のビルド環境(build.sh が使う)。Debian 12 + mipsel のクロスコンパイラ + Rust nightly(rust-src つき)。
# mipsel は Rust の Tier 3 で標準ライブラリの配布が無いので、nightly の build-std で標準ライブラリごとビルドする。
FROM rust:1-bookworm
ARG RUST_TOOLCHAIN=nightly-2026-12-24
RUN dpkg --add-architecture mipsel \
 && apt-get update \
 && apt-get install -y --no-install-recommends crossbuild-essential-mipsel cmake ninja-build git pkg-config python3 \
      ca-certificates make dpkg-dev debhelper xz-utils file \
 && rm -rf /var/lib/apt/lists/*
RUN rustup toolchain install ${RUST_TOOLCHAIN} --profile minimal -c rust-src
