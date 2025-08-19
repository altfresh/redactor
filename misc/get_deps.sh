# Installs sdl3, sdl3_ttf, sdl3_image (ubuntu, debian)

mkdir -p _deps
cd _deps

sudo apt-get update
sudo apt-get install -y cmake build-essential pkg-config
git clone https://github.com/libsdl-org/SDL.git --recurse-submodules -b main
cd SDL
mkdir build && cd build
cmake .. -DCMAKE_INSTALL_PREFIX=/usr/local
make -j$(nproc)
sudo make install
cd ../..

git clone https://github.com/libsdl-org/SDL_ttf.git --recurse-submodules -b main
cd SDL_ttf
mkdir build && cd build
cmake .. -DCMAKE_INSTALL_PREFIX=/usr/local
make -j$(nproc)
sudo make install
cd ../..

git clone https://github.com/libsdl-org/SDL_image.git --recurse-submodules -b main
cd SDL_image
mkdir build && cd build
cmake .. -DCMAKE_INSTALL_PREFIX=/usr/local
make -j$(nproc)
sudo make install
cd ../..

cd ..
rm -rf _deps