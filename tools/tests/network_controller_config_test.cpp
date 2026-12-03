#include "config.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
using namespace nc;
static Text text(const char *s) {
  Text t;
  assert(t.set(s));
  return t;
}
int main(int argc, char **argv) {
  assert(argc == 2);
  ConfigStore store(argv[1]);
  Snapshot original, current;
  Text error;
  assert(store.read(original, error) && !original.exists);
  Config c;
  Text bytes;
  assert(serialize_config(c, bytes, error));
  assert(store.save(original, bytes, error));
  assert(store.read(current, error) && current.exists);
  assert(strstr(current.bytes.c_str(), "[Match]\nName=eth0\n") &&
         strstr(current.bytes.c_str(), "DHCP=yes\n"));
  Text canonical = current.bytes;
  Config decoded;
  assert(store.decode(current, decoded, error) && decoded.dns == Dns::Automatic);
  assert(!store.save(
      original, bytes,
      error)); // Another save cannot silently overwrite a changed file.
  assert(store.restore(current, error));
  assert(store.read(current, error) && !current.exists);
  assert(store.save(current, bytes, error));
  assert(store.read(current, error));
  c.dns = Dns::Cloudflare;
  Text updated;
  assert(serialize_config(c, updated, error));
  assert(store.save(current, updated, error));
  assert(store.read(current, error) && strstr(current.bytes.c_str(), "DNS=1.1.1.1 1.0.0.1\n"));
  assert(store.restore(current, error));
  assert(store.read(current, error) && current.bytes == canonical);
  assert(!store.save(current, text("mode=dhcp\n"), error));
  char path[1024], outside[1024];
  snprintf(path, sizeof(path), "%s/20-reliefos-eth0.network", argv[1]);
  snprintf(outside, sizeof(outside), "%s/outside", argv[1]);
  int fd = open(outside, O_WRONLY | O_CREAT | O_EXCL, 0600);
  assert(fd >= 0 && write(fd, "sentinel", 8) == 8);
  close(fd);
  assert(unlink(path) == 0 && symlink(outside, path) == 0);
  assert(!store.read(current, error));
  assert(!store.save(original, bytes, error));
  fd = open(outside, O_RDONLY);
  char sentinel[9] = {};
  assert(fd >= 0 && read(fd, sentinel, 8) == 8);
  close(fd);
  assert(!strcmp(sentinel, "sentinel"));
  assert(unlink(path) == 0);
  assert(store.read(current, error));
  assert(store.save(current, bytes, error));
  assert(store.read(current, error));
  snprintf(path, sizeof(path), "%s/20-reliefos-eth0.network.bak", argv[1]);
  assert(unlink(path) == 0 && symlink(outside, path) == 0);
  assert(!store.save(current, updated, error));
  assert(!store.restore(current, error));
  // Saving and restoring a second adapter must not alter eth0's profile.
  ConfigStore second(argv[1], "eth1");
  Snapshot second_original, second_current, eth0_before;
  assert(store.read(eth0_before, error));
  assert(second.read(second_original, error) && !second_original.exists);
  assert(second.save(second_original, updated, error));
  assert(second.read(second_current, error) &&
         strstr(second_current.bytes.c_str(), "[Match]\nName=eth1\n") &&
         strstr(second_current.bytes.c_str(), "DNS=1.1.1.1 1.0.0.1\n"));
  assert(store.read(current, error) && current.bytes == eth0_before.bytes);
  assert(second.restore(second_current, error));
  assert(second.read(second_current, error) && !second_current.exists);
  ConfigStore unsafe(argv[1], "../eth1");
  assert(!unsafe.read(second_current, error));
  snprintf(path, sizeof(path), "%s/20-reliefos-eth0.network", argv[1]);
  fd = open(path, O_WRONLY | O_APPEND);
  const char directive[] = "\n[Route]\nMetric=10\n";
  assert(fd >= 0 && write(fd, directive, sizeof(directive) - 1) == sizeof(directive) - 1);
  close(fd);
  assert(store.read(current, error) && !store.decode(current, decoded, error));
  assert(!store.save(current, bytes, error)); // Preserve administrator-owned settings.
  puts("PASS Network Controller configuration: save, absence restore, backup, "
       "conflict and symlink isolation");
}
