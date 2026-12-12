#include <cerrno>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <system_error>
#include <vector>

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
// main
// ---------------------------------------------------------------------------

int main(int argc, char* argv[]) {
    Options opts;
    if (!parse_args(argc, argv, opts)) {
        print_usage();
        return 2;  
    }
    try {
        return run_and_wait(opts.command);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "mini: %s\n", e.what());
        return 125; 
    }
}