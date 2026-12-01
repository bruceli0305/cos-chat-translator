#include <Windows.h>
#include <filesystem>

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2 || GetFileType(GetStdHandle(STD_INPUT_HANDLE)) != FILE_TYPE_PIPE
        || GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_PIPE) return 1;
    const std::filesystem::path path(argv[1]);
    if (!path.is_absolute()) return 1;
    const HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) return 1;
    const auto run = reinterpret_cast<int (*)()>(GetProcAddress(module, "CoSNetworkRun"));
    const int result = run ? run() : 1;
    FreeLibrary(module);
    return result;
}
