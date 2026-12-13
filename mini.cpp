#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <linux/audit.h>
#include <linux/capability.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <net/if.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

const std::string CGROUP = "/sys/fs/cgroup/mini";

struct Options {
    std::string memory = "100M";
    double cpus = 0.5;
    std::string pids = "20";
    bool net = false;
    bool rootless = false;
    std::vector<std::pair<std::string, std::string>> volumes;
    std::string rootfs;
    std::vector<std::string> command;
    std::string dir;
    int sync[2] = {-1, -1};
};

long check(long ret, const std::string& what) {
    if (ret == -1) {
        throw std::system_error(errno, std::generic_category(), what);
    }
    return ret;
}

void write_file(const std::string& path, const std::string& value) {
    const int fd = check(open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644), "open " + path);
    const ssize_t n = write(fd, value.data(), value.size());
    const int saved_errno = errno;
    close(fd);
    if (n == -1) {
        throw std::system_error(saved_errno, std::generic_category(), "write " + path);
    }
}

int exit_code(int status) {
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return 1;
}

[[noreturn]] void exec_command(const std::vector<std::string>& args) {
    std::vector<char*> argv;
    for (const std::string& arg : args) {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    execvp(argv[0], argv.data());
    std::fprintf(stderr, "mini: cannot run %s: %s\n", argv[0], std::strerror(errno));
    _exit(127);
}

void run(const std::vector<std::string>& args) {
    const pid_t pid = check(fork(), "fork");
    if (pid == 0) {
        exec_command(args);
    }
    int status = 0;
    check(waitpid(pid, &status, 0), "waitpid");
    if (exit_code(status) != 0) {
        throw std::runtime_error(args[0] + " " + args[1] + " failed");
    }
}

struct Host {
    std::string dir;
    bool cgroup = false;
    std::string forward;

    ~Host() {
        const auto quietly = [](auto step) {
            try {
                step();
            } catch (...) {
            }
        };
        if (!forward.empty()) {
            quietly([] { run({"nft", "delete table ip mini"}); });
            quietly([this] { write_file("/proc/sys/net/ipv4/ip_forward", forward); });
        }
        if (cgroup) {
            rmdir(CGROUP.c_str());
        }
        if (!dir.empty()) {
            std::error_code ignored;
            fs::permissions(dir + "/work/work", fs::perms::owner_all, ignored);
            fs::remove_all(dir, ignored);
        }
    }
};

void drop_capabilities() {
    const unsigned long long keep = 1ULL << CAP_CHOWN | 1ULL << CAP_DAC_OVERRIDE | 1ULL << CAP_FOWNER | 1ULL << CAP_FSETID |
                                    1ULL << CAP_KILL | 1ULL << CAP_SETGID | 1ULL << CAP_SETUID | 1ULL << CAP_SETPCAP |
                                    1ULL << CAP_SETFCAP | 1ULL << CAP_NET_BIND_SERVICE | 1ULL << CAP_NET_RAW |
                                    1ULL << CAP_SYS_CHROOT | 1ULL << CAP_MKNOD | 1ULL << CAP_AUDIT_WRITE;
    for (int cap = 0; prctl(PR_CAPBSET_READ, cap) >= 0; ++cap) {
        if (!(keep >> cap & 1)) {
            check(prctl(PR_CAPBSET_DROP, cap), "drop capability " + std::to_string(cap));
        }
    }
    check(prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0), "clear ambient capabilities");
    __user_cap_header_struct header{_LINUX_CAPABILITY_VERSION_3, 0};
    __user_cap_data_struct data[2]{};
    check(syscall(SYS_capget, &header, data), "capget");
    data[0].inheritable = data[1].inheritable = 0;
    check(syscall(SYS_capset, &header, data), "capset");
}

void block_syscalls() {
    const __u32 new_namespaces = CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWPID | CLONE_NEWNET | CLONE_NEWUTS | CLONE_NEWIPC | CLONE_NEWCGROUP;
    std::vector<sock_filter> filter{
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone3, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_clone, 0, 4),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, args[0])),
        BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, new_namespaces, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    for (const long nr : {SYS_mount, SYS_umount2, SYS_pivot_root, SYS_chroot, SYS_unshare, SYS_setns, SYS_reboot, SYS_kexec_load,
                          SYS_kexec_file_load, SYS_init_module, SYS_finit_module, SYS_delete_module, SYS_bpf, SYS_perf_event_open,
                          SYS_keyctl, SYS_add_key, SYS_request_key, SYS_swapon, SYS_swapoff, SYS_open_by_handle_at,
                          SYS_userfaultfd, SYS_acct, SYS_settimeofday, SYS_clock_settime, SYS_clock_adjtime, SYS_adjtimex}) {
        filter.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, static_cast<__u32>(nr), 0, 1));
        filter.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM));
    }
    filter.push_back(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    const sock_fprog program{static_cast<unsigned short>(filter.size()), filter.data()};
    check(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0), "no_new_privs");
    check(prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program), "seccomp");
}

int child_main(void* arg) {
    const Options& opts = *static_cast<const Options*>(arg);
    try {
        close(opts.sync[1]);
        char ready = 0;
        if (read(opts.sync[0], &ready, 1) != 1) {
            return 125;
        }
        close(opts.sync[0]);
        check(sethostname("mini", 4), "sethostname");
        const int sock = check(socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0), "socket");
        ifreq lo{};
        std::strcpy(lo.ifr_name, "lo");
        check(ioctl(sock, SIOCGIFFLAGS, &lo), "read lo flags");
        lo.ifr_flags |= IFF_UP;
        check(ioctl(sock, SIOCSIFFLAGS, &lo), "bring up lo");
        close(sock);

        check(mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr), "make mounts private");
        const std::string root = opts.dir + "/merged";
        const std::string layers = "lowerdir=" + opts.rootfs + ",upperdir=" + opts.dir + "/upper,workdir=" + opts.dir + "/work";
        check(mount("overlay", root.c_str(), "overlay", 0, layers.c_str()), "mount overlay");
        check(mount("proc", (root + "/proc").c_str(), "proc", 0, nullptr), "mount /proc");
        for (const std::string name : {"null", "zero", "random", "urandom", "tty"}) {
            const std::string target = root + "/dev/" + name;
            close(check(open(target.c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0666), "create " + target));
            check(mount(("/dev/" + name).c_str(), target.c_str(), nullptr, MS_BIND, nullptr), "bind /dev/" + name);
        }
        for (const auto& [host, inside] : opts.volumes) {
            const std::string target = root + inside;
            fs::create_directories(target);
            check(mount(host.c_str(), target.c_str(), nullptr, MS_BIND | MS_REC, nullptr), "bind " + host);
        }
        check(chdir(root.c_str()), "chdir " + root);
        check(syscall(SYS_pivot_root, ".", "."), "pivot_root");
        check(umount2(".", MNT_DETACH), "detach old root");
        check(chdir("/"), "chdir /");
        if (opts.net) {
            write_file("/etc/resolv.conf", "nameserver 1.1.1.1\n");
        }
        check(setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1), "set PATH");
        drop_capabilities();
        block_syscalls();
        signal(SIGINT, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);

        const pid_t command = check(fork(), "fork");
        if (command == 0) {
            exec_command(opts.command);
        }
        for (;;) {
            int status = 0;
            const pid_t done = waitpid(-1, &status, 0);
            if (done == command) {
                return exit_code(status);
            }
            if (done == -1 && errno != EINTR) {
                return 1;
            }
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "mini: %s\n", e.what());
        return 125;
    }
}

void start_network(pid_t pid, Host& host) {
    const std::string inside = "--net=/proc/" + std::to_string(pid) + "/ns/net";
    run({"ip", "link", "add", "mini0", "type", "veth", "peer", "name", "eth0", "netns", std::to_string(pid)});
    run({"ip", "addr", "add", "10.0.0.1/24", "dev", "mini0"});
    run({"ip", "link", "set", "mini0", "up"});
    run({"nsenter", inside, "ip", "addr", "add", "10.0.0.2/24", "dev", "eth0"});
    run({"nsenter", inside, "ip", "link", "set", "eth0", "up"});
    run({"nsenter", inside, "ip", "route", "add", "default", "via", "10.0.0.1"});
    std::ifstream("/proc/sys/net/ipv4/ip_forward") >> host.forward;
    write_file("/proc/sys/net/ipv4/ip_forward", "1");
    run({"nft", "add table ip mini; add chain ip mini nat { type nat hook postrouting priority srcnat; }; "
                "add rule ip mini nat ip saddr 10.0.0.0/24 masquerade"});
}

int usage() {
    std::fprintf(stderr, "usage: mini run [--memory 100M] [--cpus 0.5] [--pids 20] [--net] [-v /host/dir:/dir]... <rootfs> <command> [args...]\n");
    return 2;
}

int main(int argc, char* argv[]) {
    if (argc < 2 || std::string(argv[1]) != "run") {
        return usage();
    }
    Options opts;
    int i = 2;
    while (i < argc && argv[i][0] == '-') {
        const std::string flag = argv[i++];
        if (flag == "--net") {
            opts.net = true;
            continue;
        }
        if (i == argc) {
            return usage();
        }
        const std::string value = argv[i++];
        const size_t colon = value.find(":/");
        char* end = nullptr;
        if (flag == "--memory") {
            opts.memory = value;
        } else if (flag == "--pids") {
            opts.pids = value;
        } else if (flag == "--cpus" && (opts.cpus = std::strtod(value.c_str(), &end)) > 0 && *end == '\0') {
        } else if (flag == "-v" && colon != std::string::npos) {
            opts.volumes.push_back({value.substr(0, colon), fs::path(value.substr(colon + 1)).lexically_normal().string()});
        } else {
            return usage();
        }
    }
    if (argc - i < 2) {
        return usage();
    }
    opts.command.assign(argv + i + 1, argv + argc);
    opts.rootless = geteuid() != 0;
    if (opts.rootless && opts.net) {
        std::fprintf(stderr, "mini: --net needs sudo\n");
        return 2;
    }

    Host host;
    try {
        opts.rootfs = fs::canonical(argv[i]);
        for (auto& [path, inside] : opts.volumes) {
            path = fs::canonical(path);
        }
        char dir[] = "/tmp/mini-XXXXXX";
        if (mkdtemp(dir) == nullptr) {
            throw std::system_error(errno, std::generic_category(), "create temporary folder");
        }
        opts.dir = host.dir = dir;
        for (const char* layer : {"/upper", "/work", "/merged"}) {
            fs::create_directory(opts.dir + layer);
        }
        if (opts.rootless) {
            std::fprintf(stderr, "mini: running without sudo, so without memory, CPU and process limits\n");
        } else {
            if (mkdir(CGROUP.c_str(), 0755) == -1 && errno != EEXIST) {
                throw std::system_error(errno, std::generic_category(), "create " + CGROUP);
            }
            host.cgroup = true;
            write_file(CGROUP + "/pids.max", opts.pids);
            write_file(CGROUP + "/memory.max", opts.memory);
            write_file(CGROUP + "/memory.swap.max", "0");
            write_file(CGROUP + "/cpu.max", std::to_string(static_cast<long>(opts.cpus * 100000)) + " 100000");
        }

        check(pipe2(opts.sync, O_CLOEXEC), "pipe");
        signal(SIGINT, SIG_IGN);
        signal(SIGQUIT, SIG_IGN);
        std::vector<char> stack(1024 * 1024);
        const int flags = CLONE_NEWUTS | CLONE_NEWPID | CLONE_NEWNS | CLONE_NEWNET | (opts.rootless ? CLONE_NEWUSER : 0) | SIGCHLD;
        const pid_t pid = check(clone(child_main, stack.data() + stack.size(), flags, &opts), "clone");
        close(opts.sync[0]);

        const std::string proc = "/proc/" + std::to_string(pid);
        if (opts.rootless) {
            write_file(proc + "/setgroups", "deny");
            write_file(proc + "/uid_map", "0 " + std::to_string(getuid()) + " 1");
            write_file(proc + "/gid_map", "0 " + std::to_string(getgid()) + " 1");
        } else {
            write_file(CGROUP + "/cgroup.procs", std::to_string(pid));
        }
        if (opts.net) {
            start_network(pid, host);
        }
        check(write(opts.sync[1], "1", 1), "start container");
        close(opts.sync[1]);

        int status = 0;
        while (waitpid(pid, &status, 0) == -1) {
            if (errno != EINTR) {
                throw std::system_error(errno, std::generic_category(), "waitpid");
            }
        }
        return exit_code(status);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "mini: %s\n", e.what());
        return 125;
    }
}
