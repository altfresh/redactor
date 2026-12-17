#include "test_common.hpp"
#include "Redactor/RemoteVfs.hpp"
#include "Services/RemoteClient.hpp"
#include "Redactor/RedactorServer.hpp"
#include "Redactor/FileTree.hpp"
#include "Basics/FS.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>

void test_remote_vfs_basic_dispatch()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "test_remote_vfs_basic_dispatch";
  fs::remove_all(root);
  fs::create_directories(root / "folder");

  std::ofstream(root / "greeting.txt") << "hello from remote server\n";
  std::ofstream(root / "folder" / "child.txt") << "child file contents\n";

  RedactorServer server;
  server.workspace_dir = fs::weakly_canonical(root).string();

  RemoteClient client;
  client.SetDirectDispatcher([&server](const std::string &raw, const std::string &cid) {
    return server.HandleJsonRpc(raw, cid);
  }, "test-vfs-cid");

  RemoteVfs remote_vfs(&client);

  // Default backend should be LocalVFS
  assert(FS::GetBackend() != &remote_vfs);

  // Switch to RemoteVFS
  FS::SetBackend(&remote_vfs);
  assert(FS::GetBackend() == &remote_vfs);

  // 1. IsDir
  assert(FS::IsDir("."));
  assert(FS::IsDir("folder"));
  assert(!FS::IsDir("greeting.txt"));

  // 2. ReadRawFileString
  auto read_greeting = FS::ReadRawFileString("greeting.txt");
  assert(read_greeting.has_value());
  assert(*read_greeting == "hello from remote server\n");

  auto read_child = FS::ReadRawFileString("folder/child.txt");
  assert(read_child.has_value());
  assert(*read_child == "child file contents\n");

  // 3. WriteRawFile
  std::string new_data = "written through FS::WriteRawFile over RemoteVfs\n";
  std::span<const U8> span((const U8*)new_data.data(), new_data.size());
  bool write_ok = FS::WriteRawFile("new_remote.txt", span);
  assert(write_ok);

  auto verify_read = FS::ReadRawFileString("new_remote.txt");
  assert(verify_read.has_value());
  assert(*verify_read == new_data);

  // 4. SamePath
  assert(FS::SamePath("./greeting.txt", "greeting.txt"));
  assert(FS::SamePath("folder/child.txt", "./folder/child.txt"));
  assert(!FS::SamePath("greeting.txt", "folder/child.txt"));

  // 5. Build FileTree using RemoteVFS
  FileTree tree(".");
  assert(tree.GetRoot() != nullptr);
  // Root should have children: greeting.txt, folder, new_remote.txt
  assert(tree.nodes.size() >= 3);

  // 6. Test symlinks over RemoteVFS
  std::error_code sym_ec;
  fs::create_symlink(root / "greeting.txt", root / "sym_greeting.txt", sym_ec);
  assert(!sym_ec);
  fs::create_directory_symlink(root / "folder", root / "sym_folder", sym_ec);
  assert(!sym_ec);

  auto list_entries = FS::ListDir(".");
  bool found_sym_file = false;
  bool found_sym_dir = false;
  for (const auto &e : list_entries) {
    if (e.path.ends_with("sym_greeting.txt")) {
      assert(e.is_symlink);
      assert(!e.is_dir);
      found_sym_file = true;
    } else if (e.path.ends_with("sym_folder")) {
      assert(e.is_symlink);
      assert(e.is_dir);
      found_sym_dir = true;
    }
  }
  assert(found_sym_file);
  assert(found_sym_dir);

  // Reset to default backend
  FS::ResetBackend();
  assert(FS::GetBackend() != &remote_vfs);

  client.Disconnect();
  fs::remove_all(root);
}
REGISTER_TEST(test_remote_vfs_basic_dispatch);

// A mount point: absolute paths under it are the served folder's, like
// relative ones (the web build's file tree makes its paths absolute); any
// other absolute path is still this machine's.
void test_remote_vfs_mount_point()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "test_remote_vfs_mount_point";
  fs::remove_all(root);
  fs::create_directories(root / "folder");
  std::ofstream(root / "greeting.txt") << "served\n";
  std::ofstream(root / "folder" / "child.txt") << "child\n";
  fs::path local = fs::temp_directory_path() / "test_remote_vfs_mount_point_local.txt";
  std::ofstream(local) << "local\n";

  assert(RemotePathUnderMount("/remote", "/remote") == std::optional<std::string>("."));
  assert(RemotePathUnderMount("/remote", "/remote/") == std::optional<std::string>("."));
  assert(RemotePathUnderMount("/remote", "/remote/a/b.txt") == std::optional<std::string>("a/b.txt"));
  assert(RemotePathUnderMount("/remote", "/remote/a/../b.txt") == std::optional<std::string>("b.txt"));
  assert(!RemotePathUnderMount("/remote", "/remote/../etc/passwd"));
  assert(!RemotePathUnderMount("/remote", "/remotely/a.txt"));
  assert(!RemotePathUnderMount("/remote", "/other/a.txt"));
  assert(!RemotePathUnderMount("", "/remote/a.txt"));

  RedactorServer server;
  server.workspace_dir = fs::weakly_canonical(root).string();
  RemoteClient client;
  client.SetDirectDispatcher([&server](const std::string &raw, const std::string &cid) {
    return server.HandleJsonRpc(raw, cid);
  }, "test-vfs-mount-cid");

  RemoteVfs remote_vfs(&client);
  // Nowhere on this machine: nothing local can answer for these paths.
  const std::string mount = "/redactor-test-mount-that-does-not-exist";
  remote_vfs.SetMount(mount + "/");
  assert(client.mount == mount);
  assert(client.ServerPath(mount + "/folder/child.txt") == "folder/child.txt");
  assert(client.ServerPath(local.string()) == local.string());
  assert(client.ServerPath("folder/child.txt") == "folder/child.txt");

  assert(remote_vfs.IsDir(mount));
  assert(remote_vfs.IsDir(mount + "/folder"));
  assert(!remote_vfs.IsDir(mount + "/greeting.txt"));
  assert(remote_vfs.ReadRawFileString(mount + "/greeting.txt") == std::optional<std::string>("served\n"));
  assert(remote_vfs.ReadRawFileString("greeting.txt") == std::optional<std::string>("served\n"));
  assert(remote_vfs.ListDir(mount + "/folder").size() == 1);
  assert(remote_vfs.SamePath(mount + "/folder/child.txt", "folder/child.txt"));

  std::string text = "written under the mount\n";
  assert(remote_vfs.WriteRawFile(mount + "/folder/new.txt", std::span<const U8>((const U8 *)text.data(), text.size())));
  assert(FS::Local::ReadRawFileString((root / "folder" / "new.txt").string()) == std::optional<std::string>(text));

  // Outside the mount point: this machine's.
  assert(remote_vfs.ReadRawFileString(local.string()) == std::optional<std::string>("local\n"));

  fs::remove_all(root);
  fs::remove(local);
}
REGISTER_TEST(test_remote_vfs_mount_point);
