# mini

A small Linux container runtime in C++, built from scratch to learn how containers work.

`mini` runs a command in its own isolated environment, using the same kernel features Docker is built on: its own process tree, hostname, network and root filesystem; limits on memory, CPU and processes; and a locked-down root user. Everything is in one file, [`mini.cpp`](mini.cpp), with no libraries beyond the C++ standard library.

```console
$ sudo ./mini run rootfs sh
/ # hostname
mini
/ # ps
PID   USER     TIME  COMMAND
    1 root      0:00 ./mini run rootfs sh
    2 root      0:00 sh
    3 root      0:00 ps
/ # cat /etc/os-release | head -1
NAME="Alpine Linux"
```

## What it does

| Feature | Kernel feature |
| --- | --- |
| Its own process tree: `ps` shows only the container, and the command runs as PID 2 under a small init | PID namespace |
| Its own hostname, `mini` | UTS namespace |
| Its own mounts, which never show up on the host | Mount namespace, made private |
| Its own network: only a loopback (`127.0.0.1`), or internet access with `--net` | Network namespace, veth pair, NAT |
| An Alpine folder as its `/`, with its own `/proc` | `pivot_root` |
| A fresh writable layer each run, so the Alpine folder is never changed | OverlayFS |
| Host folders shared inside with `-v` | Bind mounts |
| A few harmless devices: `/dev/null`, `zero`, `random`, `urandom`, `tty` | Bind mounts |
| At most 100 MB of memory (no swap), half a CPU and 20 processes, all changeable | cgroups v2 |
| Root inside keeps only 14 of root's ~40 powers | Capabilities |
| Dangerous system calls, like `mount` or loading kernel modules, are refused | seccomp |
| Runs without `sudo` too: root inside is your normal user outside | User namespace |

## Requirements

- Linux 5.11 or newer with cgroups v2 (any recent distribution). Developed on Arch Linux.
- `g++` with C++20 support, and `make`
- `ip`, `nsenter` and `nft` for `--net` (packages `iproute2`, `util-linux` and `nftables`)

## Getting a root filesystem

`mini` uses any folder that holds a Linux root filesystem. Download Alpine's "Mini root filesystem" for x86_64 from [alpinelinux.org/downloads](https://alpinelinux.org/downloads/), then:

```sh
mkdir rootfs
sudo tar -xzf alpine-minirootfs-*.tar.gz -C rootfs
```

For running without `sudo`, extract a copy as your normal user (`tar -xzf ... -C myrootfs`, no `sudo`).

## Building and running

```sh
make
sudo ./mini run rootfs sh                                # a shell inside the container
sudo ./mini run --memory 200M --cpus 1 rootfs sh         # different limits
sudo ./mini run --net rootfs ping -c1 alpinelinux.org    # with internet access
sudo ./mini run -v ~/notes:/notes rootfs ls /notes       # share a host folder
./mini run myrootfs sh                                   # without sudo
```

```
mini run [--memory 100M] [--cpus 0.5] [--pids 20] [--net] [-v /host/dir:/dir]... <rootfs> <command> [args...]
```

| Option | Meaning | Default |
| --- | --- | --- |
| `--memory` | Memory limit, as the kernel writes it: `100M`, `1G` or `max` | `100M` |
| `--cpus` | How many CPUs' worth of time, such as `0.5` or `2` | `0.5` |
| `--pids` | Most processes at once, or `max` | `20` |
| `--net` | Internet access (needs `sudo`) | off |
| `-v` | Share a host folder at a path inside; can be repeated | none |

**Exit codes:** the command's own exit code; 128 + N if signal N killed it (130 for Ctrl-C, 137 when it ran out of memory); 127 if the command could not be run; 125 if `mini` itself failed; 2 for wrong usage.

## Trying it out

Inside `sudo ./mini run rootfs sh`:

```console
/ # dd if=/dev/zero of=/dev/null bs=200M count=1     # needs 200 MB, more than the 100 MB limit
Killed
/ # time timeout 2 sh -c 'while :; do :; done'       # spin the CPU for 2 seconds
real	0m 2.00s
user	0m 1.00s                                     # only half of it was CPU time
/ # mount -t tmpfs x /mnt                            # refused: no capability, and seccomp
mount: permission denied (are you root?)
/ # touch /hello                                     # goes into the temporary layer only
```

After you exit, `rootfs/hello` doesn't exist.

## How it works

1. **The parent prepares a temporary folder** in `/tmp` with three parts for OverlayFS: `upper` (the container's changes), `work` (OverlayFS's scratch space) and `merged` (what the container will see).
2. **With `sudo`, it creates a cgroup**, `/sys/fs/cgroup/mini`, and writes the limits into `pids.max`, `memory.max`, `memory.swap.max` (0, so the container can't dodge the memory limit by swapping) and `cpu.max` (`50000 100000` means 50 ms of CPU time in every 100 ms).
3. **It calls `clone()`** with `CLONE_NEWPID`, `CLONE_NEWUTS`, `CLONE_NEWNS` and `CLONE_NEWNET`, plus `CLONE_NEWUSER` when run without `sudo`. The child starts in the new namespaces as PID 1, and waits on a pipe until the parent says "go".
4. **The parent sets up the child from outside.** With `sudo`, it puts the child in the cgroup. Without `sudo`, it writes the child's `uid_map`, which says "root inside is my user outside". With `--net`, it creates a veth pair (a virtual network cable), puts one end in the container as `eth0` (`10.0.0.2`), keeps the other as `mini0` (`10.0.0.1`), turns on IP forwarding and adds an `nft` rule that makes the container's traffic look like it comes from your computer (NAT). Then it says "go".
5. **The child sets the hostname** to `mini` and switches on the loopback device `lo`. A new network namespace starts with only `lo`, switched off.
6. **It makes every mount private**, so the mounts in the next steps never leak to the host.
7. **It mounts OverlayFS** at `merged`: the Alpine folder as the read-only bottom layer, `upper` on top for changes. Then it mounts a fresh `/proc`, binds five harmless devices into `/dev` (never the host's whole `/dev`, which would expose your disks), and binds any `-v` folders.
8. **It calls `pivot_root`**, which makes `merged` the new `/`, then detaches the old root. Unlike `chroot`, the host's files are then gone from the container's view, not just hidden.
9. **It locks root down.** It drops every capability except the 14 Docker keeps by default (capabilities are the separate powers root is made of, like `CAP_SYS_ADMIN` for mounting). Then it installs a seccomp filter: a small program the kernel runs on every system call, which refuses ones like `mount`, `unshare`, `reboot` and `init_module`.
10. **It becomes a tiny init:** it forks the command as PID 2 and waits, collecting any orphaned processes. A process running as PID 1 ignores signals it has no handler for, so having init start the command lets Ctrl-C reach the command normally.
11. **The parent waits**, then cleans up: removes the `nft` rule, restores IP forwarding, removes the cgroup and deletes the temporary folder. The kernel destroys the namespaces, every mount inside them, and the veth cable.

## What it leaves out

`mini` is a learning tool, not a replacement for Docker. Compared with a real runtime:

- **One container at a time.** All containers share one cgroup, and `--net` always uses the same names and addresses.
- **No limits without `sudo`.** A normal user can't create `/sys/fs/cgroup/mini`, so rootless runs have no memory, CPU or process limits.
- **No internet without `sudo`.** Creating the veth cable needs root on the host.
- **No images.** You download and extract the root filesystem yourself, and changes are thrown away after each run.
- **A short seccomp list.** Docker blocks about 50 system calls and checks their arguments in more detail.

**Run it only on a machine you control:** with `sudo`, root inside the container is still root on your computer, just a weaker one. `--net` turns on IP forwarding for your whole computer while the container runs.
