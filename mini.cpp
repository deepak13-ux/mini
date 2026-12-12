#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <system_error>
#include <vector>

#include <sched.h>
#include <sys/wait.h>
#include <unistd.h>

// ---------------------------------------------------------------------------
// Command line
// ---------------------------------------------------------------------------

struct Options {
    std::vector<std::string> command;   
};

void print_usage() {
    std::cerr << "usage: mini run <command> [args...]\n";
}

bool parse_args(int argc, char* argv[], Options& opts) {
    if (argc < 3 || std::string(argv[1]) != "run") {
        return false;
    }
    for (int i = 2; i < argc; ++i) {
        opts.command.push_back(argv[i]);
    }
    return true;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

long check(long ret, const std::string& what) {
    if (ret == -1) {
        throw std::system_error(errno, std::generic_category(), what);
    }
    return ret;
}

// ---------------------------------------------------------------------------
// Running programs
// ---------------------------------------------------------------------------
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

int wait_for(pid_t pid) {
    int status = 0;
    while (waitpid(pid, &status, 0) == -1) {
        if (errno != EINTR) {
            throw std::system_error(errno, std::generic_category(), "waitpid");
        }
    }
    return exit_code(status);
}

int run_and_wait(const std::vector<std::string>& args) {
    const pid_t pid = check(fork(), "fork");
    if (pid == 0) {
        exec_command(args);  // child: becomes the program
    }
    return wait_for(pid);  // parent: waits for it
}

// ---------------------------------------------------------------------------
// Signals and the container's PID 1
// ---------------------------------------------------------------------------

volatile sig_atomic_t g_forward_to = 0;

void forward_signal(int sig) {
    if (g_forward_to > 0) {
        kill(g_forward_to, sig);
    }
}

void forward_signals_to(pid_t pid) {
    g_forward_to = pid;
    struct sigaction sa {};
    sa.sa_handler = forward_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    for (int sig : {SIGINT, SIGTERM, SIGHUP, SIGQUIT}) {
        check(sigaction(sig, &sa, nullptr), "sigaction");
    }
}

int run_init(const std::vector<std::string>& command) {
    const pid_t child = check(fork(), "fork");
    if (child == 0) {
        exec_command(command);
    }
    forward_signals_to(child);
    for (;;) {
        int status = 0;
        const pid_t done = waitpid(-1, &status, 0);
        if (done == -1) {
            if (errno == EINTR) {
                continue;
            }
            throw std::system_error(errno, std::generic_category(), "waitpid");
        }
        if (done == child) {
            return exit_code(status);
        }
    }
}

// ---------------------------------------------------------------------------
// Starting the container
// ---------------------------------------------------------------------------

struct Child {
    const Options* opts;
};

int child_main(void* arg) {
    const Child* child = static_cast<const Child*>(arg);
    const Options& opts = *child->opts;
    try {
        check(sethostname("mini", 4), "sethostname");
        return run_init(opts.command);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "mini: container set-up failed: %s\n", e.what());
        return 125;
    }
}

int run_container(const Options& opts) {
    Child child{&opts};
    const int flags = CLONE_NEWUTS | CLONE_NEWPID | SIGCHLD;
    std::vector<char> stack(1024 * 1024);
    const pid_t pid = check(clone(child_main, stack.data() + stack.size(), flags, &child), "clone");
    forward_signals_to(pid);
    return wait_for(pid);
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

int main(int argc, char* argv[]) {
    Options opts;
    if (!parse_args(argc, argv, opts)) {
        print_usage();
        return 2;
    }
    try {
        return run_container(opts);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "mini: %s\n", e.what());
        return 125; 
    }
}