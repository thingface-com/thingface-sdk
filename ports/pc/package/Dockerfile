# libdevui.so for Linux x86-64 and ARM64, with OpenSSL inside (tools/pc_package.py runs it). Ubuntu 20.04: glibc 2.31, so it runs on
# whatever is as new (Debian and Raspberry Pi OS 11 on). ARM64 is cross compiled.
FROM ubuntu:20.04 AS base
RUN apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends gcc libc6-dev gcc-aarch64-linux-gnu libc6-dev-arm64-cross \
    make cmake ninja-build perl curl ca-certificates >/dev/null
ARG OPENSSL_VERSION OPENSSL_SHA256
RUN curl -fsSL -o /o.tar.gz https://github.com/openssl/openssl/releases/download/openssl-$OPENSSL_VERSION/openssl-$OPENSSL_VERSION.tar.gz \
    && echo "$OPENSSL_SHA256  /o.tar.gz" | sha256sum -c - && mkdir /openssl && tar xzf /o.tar.gz -C /openssl --strip-components=1
WORKDIR /openssl
# nothing the SDK does not use: no engines, no modules to load, no old protocols (the direct channel is DTLS 1.2)
RUN set -e; for a in x64:linux-x86_64: arm64:linux-aarch64:aarch64-linux-gnu-; do n=${a%%:*}; r=${a#*:}; mkdir -p /b/$n && cd /b/$n \
    && /openssl/Configure ${r%%:*} --cross-compile-prefix=${r#*:} --prefix=/ssl/$n --libdir=lib --openssldir=/etc/ssl no-shared no-module \
       no-tests no-apps no-docs no-legacy no-ssl3 no-tls1 no-tls1_1 no-dtls1 no-comp no-filenames -fPIC -O2 >/dev/null \
    && make -j6 build_libs >/dev/null && make install_dev >/dev/null; done

FROM base AS sdk
COPY . /sdk
# GCC 10: the C++ library of 9 does not compile a std::seed_seq of libdatachannel
RUN DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends g++-10 g++-10-aarch64-linux-gnu >/dev/null
RUN set -e; for a in x64::x86_64 arm64:aarch64-linux-gnu-:aarch64; do n=${a%%:*}; r=${a#*:}; p=${r%%:*}; \
    cmake -S /sdk -B /s/$n -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=${r#*:} \
      -DCMAKE_C_COMPILER=${p}gcc-10 -DCMAKE_CXX_COMPILER=${p}g++-10 -DOPENSSL_ROOT_DIR=/ssl/$n -DOPENSSL_USE_STATIC_LIBS=ON -DDEVUI_BUILD_TESTS=OFF -DDEVUI_BUILD_POSIX=OFF -DDEVUI_WERROR=OFF \
      -DDEVUI_BUILD_PC=ON -DDEVUI_PC_SHARED=ON -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=NEVER >/dev/null \
    && cmake --build /s/$n --target devui_shared && mkdir -p /out/$n && cp -P /s/$n/libdevui.so* /out/$n/ \
    && ${p}strip --strip-unneeded /out/$n/libdevui.so.*.*.*; done; cp /openssl/LICENSE.txt /out/OpenSSL-LICENSE.txt

FROM scratch
COPY --from=sdk /out /out
