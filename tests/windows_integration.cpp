#define RECYCLE_INTEGRATION_TEST
#define wmain production_main
#include "../recycle_cleaner.cpp"
#undef wmain

int wmain(int argc, wchar_t** argv) {
    _setmode(_fileno(stdout), _O_U16TEXT);
    _setmode(_fileno(stderr), _O_U16TEXT);
    if (argc < 3) return 2;
    const std::vector<std::wstring> roots{argv[1], argv[2]};
    std::vector<std::wstring> args;
    for (int i = 3; i < argc; ++i) args.emplace_back(argv[i]);
    auto options = recycle::parse_args(args);
    if (!options || options->help) return 2;
    try {
        require_admin_and_privileges(options->apply);
        return Cleaner(*options).run_test_roots(roots);
    } catch (const Failure& error) {
        std::wcerr << error.action << L" | Win32=" << error.code << L"\n";
    } catch (const std::exception& error) {
        std::wcerr << L"Unexpected test harness error\n";
    }
    return 2;
}
