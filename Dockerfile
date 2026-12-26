# check=skip=FromPlatformFlagConstDisallowed

# pdlang (https://github.com/RebelTechnology/pdlang), built in its own stage: the image keeps the compiler, pdlang.h and
# the externals runtime's sources, not Rust or LLVM. The versions and checksums are pdlang's ci/Dockerfile's.
FROM --platform=linux/amd64 ubuntu:24.04 AS pdlang
ENV DEBIAN_FRONTEND=noninteractive
ARG PDLANG_REF=f6634ce2c8f151ca798a355e21277a2e271f7a8e
ARG LLVM_VER=23.1.4
ARG LLVM_SHA256=25d814fda50d5fb0084b42be09605d8b1595d49d5e2e03a3345d7e112ff6f9f3
ARG RUST_VER=1.99.1
ARG RUST_SHA256=231fcae47ee950621374725b5fc3b5441d2fbda2955ac45dd7dc816d8876cfe7
ARG ARM_GNU_VER=13.3.rel1
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential ca-certificates curl git xz-utils \
        libzstd-dev zlib1g-dev libxml2-dev libffi-dev libncurses-dev \
    && rm -rf /var/lib/apt/lists/*
# LLVM: llvm-config, clang (the externals runtime's compiler) and its headers, LLVM's headers and static libraries
RUN curl -sSfL -o /tmp/llvm.tar.xz \
      "https://github.com/llvm/llvm-project/releases/download/llvmorg-${LLVM_VER}/LLVM-${LLVM_VER}-Linux-X64.tar.xz" \
 && echo "${LLVM_SHA256}  /tmp/llvm.tar.xz" | sha256sum -c - \
 && mkdir -p /opt/llvm \
 && tar xJf /tmp/llvm.tar.xz -C /opt/llvm --strip-components=1 --wildcards \
      '*/bin/llvm-config' '*/bin/clang' '*/bin/clang-[0-9]*' '*/include/llvm' '*/include/llvm-c' \
      '*/lib/libLLVM*.a' '*/lib/libPolly*.a' '*/lib/clang' '*/lib/cmake/llvm' \
 && rm /tmp/llvm.tar.xz
# llvm-sys tries llvm-config-23 first; under x86-64 emulation a missing program spawns with no output, which it can't parse
RUN ln -s llvm-config /opt/llvm/bin/llvm-config-23
RUN curl -sSfL -o /tmp/rust.tar.xz "https://static.rust-lang.org/dist/rust-${RUST_VER}-x86_64-unknown-linux-gnu.tar.xz" \
 && echo "${RUST_SHA256}  /tmp/rust.tar.xz" | sha256sum -c - \
 && tar xJf /tmp/rust.tar.xz -C /tmp \
 && /tmp/rust-${RUST_VER}-x86_64-unknown-linux-gnu/install.sh --prefix=/opt/rust \
      --components=rustc,cargo,rust-std-x86_64-unknown-linux-gnu \
 && rm -rf /tmp/rust.tar.xz /tmp/rust-${RUST_VER}-x86_64-unknown-linux-gnu
# newlib's headers, for the device's externals runtime (-fextrt=embed): the Arm toolchain the image builds with
RUN curl -sSfL -o /tmp/arm.tar.xz \
      "https://developer.arm.com/-/media/Files/downloads/gnu/${ARM_GNU_VER}/binrel/arm-gnu-toolchain-${ARM_GNU_VER}-x86_64-arm-none-eabi.tar.xz" \
 && mkdir -p /opt/arm \
 && tar -xJf /tmp/arm.tar.xz -C /opt/arm --strip-components=1 --wildcards '*/arm-none-eabi/include' \
 && rm /tmp/arm.tar.xz
ENV PATH=/opt/rust/bin:/opt/llvm/bin:$PATH \
    LLVM_SYS_231_PREFIX=/opt/llvm \
    ARM_GNU=/opt/arm
RUN git init -q /src/pdlang && cd /src/pdlang \
 && git fetch -q --depth 1 https://github.com/RebelTechnology/pdlang.git "${PDLANG_REF}" \
 && git checkout -q FETCH_HEAD \
 && cargo build --release --locked --quiet \
 && mkdir -p /opt/pdlang/target/release \
 && cp target/release/pdlang /opt/pdlang/target/release/ \
 && cp -r include externals LICENSE /opt/pdlang/ \
 && mkdir -p /opt/pdlang/tests/tools && cp tests/tools/ext_descgen.py /opt/pdlang/tests/tools/ \
 && /opt/pdlang/target/release/pdlang --version

# SOUL only ships x86_64 Linux binaries.
FROM --platform=linux/amd64 ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive

# One image for every platform: the libraries of each one in PLATFORMS are built below, into Libraries/lib/<platform>/,
# and `make <platform>` (e.g. make owl3) in the container picks one.
ARG PLATFORMS="owl1 owl2 owl3"

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential \
        make \
        cmake \
        git \
        ca-certificates \
        python3 \
        python3-pip \
        python3-venv \
        pipx \
        libasound2-dev \
        libcurl4-openssl-dev \
        pkg-config \
        curl \
        wget \
        unzip \
        bzip2 \
        xz-utils \
        zlib1g-dev \
        libfreetype-dev \
        libx11-dev \
        libxext-dev \
        libxinerama-dev \
        libxrandr-dev \
        libxcursor-dev \
        libgl1-mesa-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /owl

RUN wget -q -O /tmp/arm.tar.xz \
      "https://developer.arm.com/-/media/Files/downloads/gnu/13.3.rel1/binrel/arm-gnu-toolchain-13.3.rel1-x86_64-arm-none-eabi.tar.xz" \
 && mkdir -p /opt/arm \
 && tar -xJf /tmp/arm.tar.xz -C /opt/arm --strip-components=1 \
 && rm /tmp/arm.tar.xz
ENV ARMGCC=/opt/arm
ENV PATH=$ARMGCC/bin:$PATH

RUN wget -q -O /tmp/faust.tar.gz \
      "https://github.com/grame-cncm/faust/releases/download/2.88.0/faust-2.88.0.tar.gz" \
 && mkdir -p /opt/faust-src \
 && tar -xzf /tmp/faust.tar.gz -C /opt/faust-src --strip-components=1 \
 && rm /tmp/faust.tar.gz \
 && mkdir -p /opt/faust-src/build/faustdir \
 && cd /opt/faust-src/build/faustdir \
 && cmake -C ../backends/light.cmake -C ../targets/regular.cmake \
      -DCMAKE_BUILD_TYPE=Release -DINCLUDE_HTTP=off -DINCLUDE_OSC=off \
      -DINCLUDE_STATIC=off -DINCLUDE_DYNAMIC=off -DINCLUDE_EXECUTABLE=on \
      -DWORKLET=off -DLIBSDIR=lib -G 'Unix Makefiles' .. 2>&1 | tail -5 \
 && make -j"$(nproc)" 2>&1 | tail -6 \
 && make install 2>&1 | tail -4 \
 && faust --version | head -1

# SOUL is discontinued upstream (successor: Cmajor); 1.0.82 is the final release.
RUN curl -sSLf -o /tmp/soul.zip \
        https://github.com/soul-lang/SOUL/releases/download/1.0.82/binaries-linux-combined.zip \
 && unzip -o /tmp/soul.zip -d /tmp/soul \
 && install -m 0755 /tmp/soul/linux/x64/soul /usr/local/bin/soul \
 && rm -rf /tmp/soul /tmp/soul.zip \
 && soul --version 2>&1 | head -1

RUN git clone --depth 1 --branch 7.0.1 \
      https://github.com/emscripten-core/emsdk.git /opt/emsdk \
 && cd /opt/emsdk \
 && ./emsdk install 7.0.1 \
 && ./emsdk activate 7.0.1 \
 && ln -sf "$(ls -d /opt/emsdk/node/*/bin | head -1)/node" /usr/local/bin/node \
 && node --version
ENV EMSDK=/opt/emsdk
ENV PATH=/opt/emsdk/upstream/emscripten:$PATH

RUN pipx install hvcc==0.17.3 \
 && /root/.local/bin/hvcc --version 2>&1 | head -1 || pip3 install --break-system-packages hvcc==0.17.3
ENV PATH=/root/.local/bin:$PATH

RUN git clone --depth 1 https://github.com/pingdynasty/FirmwareSender.git /opt/FirmwareSender \
 && make -C /opt/FirmwareSender/Builds/Linux CONFIG=Release \
 && install -m 0755 \
        "$(find /opt/FirmwareSender/Builds/Linux/build -type f -name FirmwareSender | head -1)" \
        /usr/local/bin/FirmwareSender \
 && echo "FirmwareSender installed"

# pdlang: the compiler on the PATH (pdlang.mk finds pdlang.h and the externals runtime beside it), and the cyclone and
# ELSE externals libraries where cyclone.mk and else.mk look for them
COPY --from=pdlang /opt/pdlang /opt/pdlang
RUN ln -sf /opt/pdlang/target/release/pdlang /usr/local/bin/pdlang
ARG PDLANG_CYCLONE_REF=82309ee2c5f30b66cd088ad81f94aa4f68be0e3e
ARG PDLANG_ELSE_REF=17f5e025871b4d52d197e62a82fa8db46331ac6e
RUN for r in cyclone:${PDLANG_CYCLONE_REF} else:${PDLANG_ELSE_REF}; do \
      n=${r%%:*}; d=/opt/pdlang-$n; \
      git init -q $d && git -C $d fetch -q --depth 1 https://github.com/pingdynasty/pdlang-$n.git ${r#*:} \
      && git -C $d checkout -q FETCH_HEAD && rm -rf $d/.git || exit 1; \
    done

# Requires the DaisySP submodule: run `git submodule update --init` first.
COPY . /owl

RUN ln -sf /usr/local/bin/soul /owl/Tools/soul \
 && ln -sf /usr/local/bin/FirmwareSender /owl/Tools/FirmwareSender \
 && ln -sfn /opt/pdlang-cyclone /owl/Libraries/pdlang-cyclone \
 && ln -sfn /opt/pdlang-else /owl/Libraries/pdlang-else

# each platform's libraries, and the web libraries
RUN make -j $(for p in ${PLATFORMS}; do printf 'libs-%s ' $p; done) libs-web

# the pdlang externals libraries, cyclone and ELSE, for each platform and for the host (cli)
RUN make -j $(for p in ${PLATFORMS} cli; do printf 'pdlang-libs-%s ' $p; done) LIBS="owl-dsp daisysp cyclone else"

RUN echo "=== toolchain versions (libraries: ${PLATFORMS}) ===" \
 && arm-none-eabi-gcc --version | head -1 \
 && gcc --version | head -1 \
 && (faust --version 2>&1 | head -1) \
 && (soul version 2>&1 | grep -m1 "SOUL version") \
 && (emcc --version 2>&1 | head -1) \
 && node --version \
 && (hvcc --version 2>&1 | head -1 || echo "hvcc via pipx") \
 && pdlang --version \
 && echo "base: ubuntu 24.04"

CMD ["make", "help"]
