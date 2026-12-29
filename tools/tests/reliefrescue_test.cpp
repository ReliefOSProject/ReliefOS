// SPDX-License-Identifier: Apache-2.0
#include "model.h"
#include <cassert>
#include <cstdio>

int main()
{
    using namespace rescue;
    std::vector<Device> devices;
    assert(parse_devices(R"({"blockdevices":[
      {"path":"/dev/sda","type":"disk","pkname":null},
      {"path":"/dev/sda1","pkname":"/dev/sda","type":"part","fstype":"vfat",
       "size":536870912,"ro":false,"mountpoints":[null],"label":"EFI / backup @ test"},
      {"path":"/dev/nvme0n1p2","pkname":"/dev/nvme0n1","type":"part","fstype":"ext4",
       "size":42949672960,"ro":true,"mountpoints":[null,"/target"],"partuuid":"test-uuid"}
    ]})", devices));
    assert(devices.size() == 2 && devices[0].path == "/dev/sda1");
    assert(devices[0].size == 536870912 && !devices[0].mounted && !devices[0].readonly);
    assert(devices[1].mounted && devices[1].readonly && devices[1].size == 42949672960ull);
    assert(devices[0].label == "EFI / backup @ test");
    assert(!parse_devices("garbage", devices));
    assert(!parse_devices("{}", devices));
    assert(!parse_devices(R"({"blockdevices":{}})", devices));
    assert(!parse_devices(R"({"blockdevices":[{"type":"part","path":"/etc/shadow","pkname":"/dev/sda"}]})", devices));
    assert(devices.size() == 2); // Failed refresh preserves the last complete inventory.
    assert(parse_devices(R"({"blockdevices":[]})", devices) && devices.empty());

    std::vector<std::string> accounts;
    assert(parse_accounts("root:x:0:0:root:/root:/bin/bash\n"
        "daemon:x:1:1:daemon:/:/usr/bin/nologin\n"
        "alice:x:1000:1000:Alice:/home/alice:/bin/bash\n"
        "noshell:x:1001:1001::/home/noshell:/bin/false\n"
        "bob:x:1002:1002::/home/bob:\n"
        "nobody:x:65534:65534::/:/usr/bin/nologin\n", accounts));
    assert((accounts == std::vector<std::string>{"root", "alice", "bob"}));
    assert(!parse_accounts("root:x:0:0:root:/root:/bin/bash\nroot:x:0:0:root:/root:/bin/sh\n", accounts));
    assert(!parse_accounts("alice:x:invalid:1000::/:/bin/sh\n", accounts));
    assert(!parse_accounts("../root:x:0:0:root:/:/bin/sh\n", accounts));
    assert(!parse_accounts("broken account", accounts));
    assert(safe_scalar("5.4.1-abi123", 31));
    assert(!safe_scalar("../other", 31) && !safe_scalar("..", 31));
    assert(!safe_scalar("x\nroot", 64));
    assert(!valid_password("") && !valid_password("x:y") && !valid_password("x\ny"));
    assert(!valid_password(std::string("a\0b", 3)));
    assert(valid_password("P@ss word\t中文"));
    assert(valid_password(std::string(512, 'x')) && !valid_password(std::string(513, 'x')));
    for (int status = 0; status < 256; ++status) {
        assert(fsck_success("ext4", true, status) == (status < 4));
        assert(fsck_success("ext3", false, status) == (status < 4));
        assert(fsck_success("vfat", false, status) == (status == 0));
        assert(fsck_success("vfat", true, status) == (status == 0 || status == 1));
    }
    assert(!fsck_success("ext4", false, -1));
    puts("PASS ReliefRescue inventory, login accounts, password transport and checker exit semantics");
}
