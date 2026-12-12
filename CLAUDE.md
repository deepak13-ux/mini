# mini

A small container runtime in C++, built as a learning project. The user (Deepak) is new to Linux internals and is following a 14-day plan, "Linux Systems & Mini Container Runtime: Learning Plan" (started 2026-12-08, 2 hours a day). Each day teaches one kernel feature, tries it from the shell, then adds it to `mini`.

## How to help

- The user types the code themselves; that is how the plan teaches each system call. Explain, review and debug, but don't write or rewrite `mini`'s source unless asked.
- Explain from first principles: define each term before using it, and prefer a small shell command that shows the feature over a long explanation.
- For every day, give extra shell experiments beyond the plan's Try steps, so the user can watch what the kernel is doing: what to type, what they'll see, and why. Test them on this machine first. Prefer rootless versions (`unshare --user --map-root-user ...`) over `sudo` when they show the same thing.
- Stay inside the plan's scope. Don't add features from later days, or beyond the plan, unless asked.

## The plan, by day

| Day | Feature | Milestone |
| --- | --- | --- |
| 1 | Skeleton: parse `mini run <cmd> [args...]` | |
| 2 | `fork`, `execvp`, `waitpid`, shell-style exit codes | 0 |
| 3 | `clone` with new PID and UTS namespaces; PID 1 init that forwards signals and reaps zombies | 1 |
| 4 | IPC namespace; inspecting namespaces | |
| 5 | Mount namespace; make every mount private | |
| 6 | Own root filesystem: `pivot_root`, small `/dev`, `/proc`, `/sys` | 2 |
| 7 | OverlayFS layer per container, `-v` volumes, `--read-only`, `cleanup.sh` | 3 |
| 8 | A cgroup v2 group per container | |
| 9 | `--memory`, `--cpus`, `--pids`; go-byte pipe; cgroup namespace | 4 |
| 10 | Capabilities, `no_new_privs`, seccomp, masked `/proc` paths | 5 |
| 11 | User namespace: rootless mode without `sudo` | 6 |
| 12 | Networking by hand: bridge, veth, NAT (no code) | |
| 13 | Networking in `mini`: bridge `mini0`, `10.88.0.0/24`, `-p` ports | 7 |
| 14 | Clean-up on failure, `tests.sh`, README, sanitizer build | |

## Conventions from the plan

- Build: `g++ -std=c++20 -Wall -Wextra -g`. Day 10 adds `-lseccomp -lcap`.
- A failed system call becomes `std::system_error` through `check(ret, "what")`.
- Exit codes: the command's own code, 128 + signal number, 127 when the command can't be run, 125 when `mini` itself fails, 2 for bad usage.
- In the child after `fork` or `clone`, no exception may escape: print it and `_exit`.
- Everything `mini` creates on the host is recorded in one `Container` struct and removed by one `cleanup()`.

## Safety rules (the user runs this directly on their Arch laptop)

1. Commit before each test run.
2. Never try mounts in a normal shell; use `sudo unshare --mount --propagation private bash`.
3. Unmount before deleting. `rm -rf` through a bind mount deletes the real host files.
4. Run fork bombs and memory hogs only inside a cgroup with limits.
5. Name everything with a `mini` prefix: bridge `mini0`, cgroups under `/sys/fs/cgroup/mini/`, nftables table `inet mini`, files under `/var/lib/mini/`.
6. Note a setting before changing it, especially `net.ipv4.ip_forward`.
7. Edit and build as the normal user; use `sudo` only to run.

## This repo vs the plan

- The source is `src/main.cpp`; the plan calls it `mini.cpp`.
- `rootfs/` is an extracted Alpine 3.24 minirootfs and is not committed. The plan keeps the image at `/var/lib/mini/images/alpine`.
- GitHub: `deepak13-ux/mini`. Work happens on `master` and is merged into `main` by pull request.
