FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y \
    build-essential \
    cmake \
    git \
    pkg-config \
    libasound2-dev libpulse-dev libaudio-dev libjack-dev libsndio-dev \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev \
    libxi-dev libxss-dev libxkbcommon-dev libdrm-dev libgbm-dev \
    libgl1-mesa-dev libgles2-mesa-dev libegl1-mesa-dev \
    libdbus-1-dev libibus-1.0-dev libudev-dev fcitx-libs-dev \
    libpipewire-0.3-dev libwayland-dev libdecor-0-dev liburing-dev \
    libfreetype-dev libharfbuzz-dev libxtst-dev

# Clone and install SDL3
RUN git clone https://github.com/libsdl-org/SDL.git -b main /tmp/SDL && \
    cd /tmp/SDL && mkdir build && cd build && \
    cmake .. -DCMAKE_INSTALL_PREFIX=/usr/local -DCMAKE_BUILD_TYPE=Release && \
    make -j$(nproc) && make install && rm -rf /tmp/SDL

# Clone and install SDL3_ttf
RUN git clone https://github.com/libsdl-org/SDL_ttf.git -b main /tmp/SDL_ttf && \
    cd /tmp/SDL_ttf && mkdir build && cd build && \
    cmake .. -DCMAKE_INSTALL_PREFIX=/usr/local -DCMAKE_BUILD_TYPE=Release && \
    make -j$(nproc) && make install && rm -rf /tmp/SDL_ttf

# Clone and install SDL3_image
RUN git clone https://github.com/libsdl-org/SDL_image.git -b main /tmp/SDL_image && \
    cd /tmp/SDL_image && mkdir build && cd build && \
    cmake .. -DCMAKE_INSTALL_PREFIX=/usr/local -DCMAKE_BUILD_TYPE=Release && \
    make -j$(nproc) && make install && rm -rf /tmp/SDL_image

# Copy Redactor source code
WORKDIR /app
COPY . .

# Build Redactor
RUN mkdir build && cd build && \
    cmake .. -DCMAKE_BUILD_TYPE=Release && \
    make -j$(nproc) redactor

# Setup isolated workspace
RUN mkdir -p /workspace

EXPOSE 9000

# Run redactor in serve mode
CMD ["/app/build/redactor", "--serve=9000", "--workspace=/workspace"]
