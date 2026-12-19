#include "../src/windows_path.hpp"

#include <cstdio>

int main() {
    using windows_path::wideToUtf8;
    if (wideToUtf8(L"C:\\ROMs\\Test.sfc") != "C:\\ROMs\\Test.sfc" ||
        wideToUtf8(L"C:\\ROMs\\\u65e5\u672c") != u8"C:\\ROMs\\\u65e5\u672c" ||
        !wideToUtf8(L"").empty() || !wideToUtf8(nullptr).empty()) {
        std::puts("FAIL: Windows path conversion");
        return 1;
    }
    return 0;
}
