# Installs sdl3, sdl3_ttf, sdl3_image (ubuntu, debian)
#
# Pinned to releases, the same ones the Windows build uses (and Homebrew ships,
# for macOS; see .github/workflows/platforms.yml). Building `main` gave whatever
# SDL had that day, and one such snapshot leaks every detached thread.
SDL_VERSION=3.4.16
SDL_TTF_VERSION=3.2.2
SDL_IMAGE_VERSION=3.4.6

set -e

mkdir -p _deps
cd _deps

sudo apt-get update
sudo apt-get install -y cmake build-essential pkg-config

# Builds and installs libsdl-org/<repo> at release-<version>.
install_sdl_lib() {
  git clone https://github.com/libsdl-org/$1.git --recurse-submodules --depth 1 --shallow-submodules -b release-$2
  cd $1
  mkdir build && cd build
  cmake .. -DCMAKE_INSTALL_PREFIX=/usr/local
  make -j$(nproc)
  sudo make install
  cd ../..
}

install_sdl_lib SDL $SDL_VERSION
install_sdl_lib SDL_ttf $SDL_TTF_VERSION
install_sdl_lib SDL_image $SDL_IMAGE_VERSION

cd ..
rm -rf _deps
