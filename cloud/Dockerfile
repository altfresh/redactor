# The image for one workspace: `redactor --serve` on /workspace.
#
# Build from the repository root, with the submodules checked out (SDL,
# SDL_ttf and SDL_image are built from vendored/, at the releases the
# repository pins):
#
#   git submodule update --init --recursive
#   docker build -f cloud/Dockerfile -t redactor-server .
#
# See cloud/README.md for running it.

FROM debian:trixie-slim AS build

RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential ca-certificates cmake git libsqlite3-dev pkg-config \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . .

# The server opens no window, so SDL is built without its display backends
# (SDL_UNIX_CONSOLE_BUILD lets it configure without the X11 and Wayland
# headers), which also keeps their libraries out of the runtime image.
# BUILD_NATIVE=OFF: wasm3 otherwise compiles with -march=native, and the
# image would only run on CPUs like the one that built it.
RUN cmake -S . -B /build \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
      -DSDL_UNIX_CONSOLE_BUILD=ON \
      -DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_KMSDRM=OFF \
      -DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF -DSDL_VULKAN=OFF \
      -DBUILD_NATIVE=OFF \
    && cmake --build /build --target redactor -j"$(nproc)" \
    && strip /build/redactor


FROM debian:trixie-slim

# git for the source control panel, the language servers the editor looks
# for by default (clangd, typescript-language-server, pyright), and tini to
# reap what terminals and language servers leave behind.
RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates clangd curl git libsqlite3-0 nodejs npm openssh-client tini \
    && npm install --global \
      typescript-language-server@4.3.3 typescript@5.3.3 pyright@1.1.414 \
    && npm cache clean --force \
    && rm -rf /var/lib/apt/lists/*

RUN useradd --create-home --uid 1000 --shell /bin/bash redactor \
    && mkdir /workspace \
    && chown redactor:redactor /workspace

COPY --from=build /build/redactor /usr/local/bin/redactor

USER redactor
ENV SHELL=/bin/bash
WORKDIR /workspace
VOLUME /workspace
EXPOSE 9000

HEALTHCHECK --interval=30s --timeout=3s --start-period=5s \
  CMD curl -fsS http://127.0.0.1:9000/health || exit 1

# The token comes from REDACTOR_SERVER_TOKEN, or from a file named with
# --token-file=. Without either the server makes a random one, which nothing
# outside the container can read.
ENTRYPOINT ["tini", "--"]
CMD ["redactor", "--serve=9000", "--host=0.0.0.0", "--workspace=/workspace"]
