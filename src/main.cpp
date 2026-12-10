#include <iostream>
#include <string>
#include <vector>

namespace {
struct RunOptions {
    std::vector<std::string> command;  // command[0] is the program, the rest are its arguments
};

void print_usage(const char* prog) {
    std::cerr << "usage: " << prog << " run <command> [args...]\n"
              << "example: " << prog << " run ls -l\n";
}

// argv looks like this for "./mini run ls -l":
//   argv[0] = "./mini"   (the program itself)
//   argv[1] = "run"      (the sub-command)
//   argv[2] = "ls"       (the command to run)
//   argv[3] = "-l"       (its arguments...)
// Returns false if there is no command after "run".
bool parse_run(int argc, char* argv[], RunOptions& opts) {
    if (argc < 3) {
        return false;
    }
    for (int i = 2; i < argc; ++i) {
        opts.command.emplace_back(argv[i]);
    }
    return true;
}

int cmd_run(const RunOptions& opts) {
    std::cout << "program:   " << opts.command[0] << "\n";
    std::cout << "arguments:";
    for (std::size_t i = 1; i < opts.command.size(); ++i) {
        std::cout << " [" << opts.command[i] << "]";
    }
    std::cout << "\n";
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc < 2) {
        print_usage(argv[0]);
        return 2;  // 2 is the usual exit code for "you used the program wrong"
    }

    const std::string sub = argv[1];

    if (sub == "-h" || sub == "--help") {
        print_usage(argv[0]);
        return 0;
    }

    if (sub == "run") {
        RunOptions opts;
        if (!parse_run(argc, argv, opts)) {
            print_usage(argv[0]);
            return 2;
        }
        return cmd_run(opts);
    }

    std::cerr << "mini: unknown command '" << sub << "'\n";
    print_usage(argv[0]);
    return 2;
}