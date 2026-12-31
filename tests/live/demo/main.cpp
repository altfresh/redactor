#include "world.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

int main(int argc, char **argv)
{
  bool plain = argc > 1 && strcmp(argv[1], "--plain") == 0;
  World world;
  for (;;) {
    world.Step();
    std::string picture = world.Draw();
    std::string status = world.Status();
    if (!plain) printf("\x1b[H\x1b[2J");
    printf("%s%s\n", picture.c_str(), status.c_str());
    if (plain) printf("--\n");
    fflush(stdout);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
  }
}
