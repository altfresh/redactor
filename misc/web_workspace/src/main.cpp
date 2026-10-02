#include <cstdio>
#include <string>
#include <vector>

struct Task
{
  std::string title;
  bool done = false;
};

int main()
{
  std::vector<Task> tasks = {
    {"Try the editor in the browser", true},
    {"Drag a file from your desktop into the window"},
    {"Reload the page - your edits are still here"},
  };

  for (const Task &task : tasks) {
    std::printf("[%c] %s\n", task.done ? 'x' : ' ', task.title.c_str());
  }
  return 0;
}
