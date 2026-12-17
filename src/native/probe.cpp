#include "fsu-usb.h"
#include "calibration.h"
#include <cstdio>
#include <cwchar>
#include <vector>

int wmain(int argc, wchar_t **argv)
{
    if (argc == 3 && std::wcscmp(argv[1], L"--find-edge") == 0) {
        FILE *in = _wfopen(argv[2], L"rb");
        if (!in) { std::perror("Open calibration frame"); return 4; }
        std::vector<uint8_t> frame(FSU_EDGE_WIDTH * FSU_EDGE_HEIGHT);
        size_t count = std::fread(frame.data(), 1, frame.size(), in);
        bool complete = count == frame.size() && std::fgetc(in) == EOF && !std::ferror(in);
        std::fclose(in);
        if (!complete) { std::fputs("Expected a 5400 x 350 grayscale frame.\n", stderr); return 4; }
        FsuEdge mark{};
        if (!fsu_find_edge(frame.data(), frame.size(), &mark)) {
            std::fputs("Optical mark missing.\n", stderr);
            return 5;
        }
        std::printf("Optical mark x=%u y=%u threshold=%u\n", mark.x, mark.y, mark.threshold);
        return 0;
    }
    bool check_link = argc == 2 && std::wcscmp(argv[1], L"--check-link") == 0;
    if (argc != 1 && !check_link) {
        std::fputs("Usage: fsu101-usb-check [--check-link | --find-edge frame.raw]\n", stderr);
        return 1;
    }
    FsuUsbScanner scanner;
    DWORD error = scanner.open();
    if (error) {
        if (error == ERROR_NOT_FOUND)
            std::fputs("No FSU101 imaging interface. Connect the scanner to Windows and check its USB binding.\n", stderr);
        else
            std::fprintf(stderr, "Could not open one FSU101 (Windows error %lu).\n", error);
        return 2;
    }
    std::wprintf(L"USB 1083:162e  %ls\n", scanner.path().c_str());
    std::uint8_t status = 0;
    error = scanner.read_status(status);
    if (error) {
        std::fprintf(stderr, "GL846 status read failed (Windows error %lu).\n", error);
        return 3;
    }
    std::wprintf(L"GL846 status 0x%02x  home=%d  lamp=%d  motor=%d  buffer_empty=%d\n",
                 unsigned(status), !!(status & 8), !!(status & 4), !!(status & 1), !!(status & 64));
    if (check_link) {
        error = scanner.check_bulk_link();
        if (error) {
            std::fprintf(stderr, "USB bulk link check failed (Windows error %lu).\n", error);
            return 6;
        }
        std::wprintf(L"Bulk endpoints 81/02 found; two 4-byte controller RAM reads completed.\n");
    }
    return 0;
}
