#include "../src/native/controller.h"
#include "../src/native/buttons.h"
#include "../src/native/gamma.h"
#include "../src/native/gray300-profile.h"
#ifdef _WIN32
#include "../src/native/vendor-ioctl.h"
#endif
#include <cassert>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {
void dump(const std::filesystem::path& dir, const char* name, std::span<const std::uint8_t> bytes)
{
    if (dir.empty()) return;
    std::ofstream file(dir / name, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    assert(file.good());
}

void profiles(const std::filesystem::path& dir)
{
    using namespace fsu101;
    std::array<std::uint8_t,512> table{};
    assert(gray_gamma_table(110, table));
    dump(dir, "gamma", table);
    assert(!gray_gamma_table(0, table) && !gray_gamma_table(301, table));
    assert(gray_gamma_table(100, table));
    for (unsigned i = 0; i < 256; ++i)
        assert(table[i*2] == 0 && table[i*2+1] == i);
    using enum Ramp300;
    for (const auto& [name, p] : {std::pair{"edge-travel",edge_travel}, {"edge",edge_acquisition},
             {"edge-return",edge_return}, {"shading",shading_acquisition}, {"shading-return",shading_return},
             {"page-travel",page_travel}, {"page",page_acquisition},
             {"shading600",shading600},
             {"shading-rgb300",shading_rgb300},
             {"page-rgb300",page_rgb300},
             {"shading-rgb600",shading_rgb600},
             {"shading-gray1200",shading_gray1200},
             {"shading-rgb1200",shading_rgb1200},
             {"page-1200",page1200}})
    {
        std::array<std::uint8_t,2040> ramp{};
        assert(make_ramp300(p, ramp));
        dump(dir, name, ramp);
        if (p==page_acquisition) dump(dir,"legal-gray-deceleration",std::span(ramp).first(510));
    }
    dump(dir, "constant-937", constant_period300(937));
    dump(dir, "constant-687", constant_period300(687));
    dump(dir, "quarter-phase", phase_table300(true));
    dump(dir, "half-phase", phase_table300(false));
}

void test_staging()
{
    unsigned n = 0, polls = 0;
    constexpr std::array<std::uint32_t,4> banks{0x10000000,0x10008000,0x10004000,0x1000c000};
    auto write = [&](std::uint32_t addr, std::span<const std::uint8_t> bytes) {
        assert(polls == n+1 && n < banks.size() && addr == banks[n]);
        assert(bytes.size() == 2040);
        unsigned last = bytes[2038] + 256u * bytes[2039];
        assert(last == (n==3 ? 750u : 687u));
        ++n;
        return 0u;
    };
    assert(fsu101::stage_page_ramps300([&](){++polls;return 0u;}, write)==0 && n==4);
    assert(fsu101::stage_page_ramps300([](){return 170u;}, write)==170 && n==4);
}

void test_upload(unsigned fail_at)
{
    unsigned step = 0;
    auto advance = [&]() { return ++step == fail_at ? 31u : 0u; };
    auto status = [&](std::uint8_t& flags) { assert(step % 5 == 0); flags = 0xc8; return advance(); };
    auto control = [&](fsu101::VendorControl setup, std::span<std::uint8_t> pair) {
        assert(setup.type == 0x40 && setup.request == 0x83 && setup.value == 0x83 && setup.index == 0);
        assert(pair.size() == 2 && (step % 5 == 1 ? pair[0]==0xbd && pair[1]==0 :
                                   step % 5 == 2 && pair[0]==0xbe && pair[1]==7));
        return advance();
    };
    auto write = [&](std::uint32_t address, std::span<const std::uint8_t> data) {
        if (step % 5 == 3) {
            assert(address == 0x01000000 + 512*(step/5) && data.size() == 512);
            std::uint32_t hash = 2166136261u;
            for (auto byte : data) hash = (hash ^ byte) * 16777619u;
            assert(hash == 0xe15bc43e); // three matching tables on the physical USB wire
        } else {
            assert(step % 5 == 4 && address == 0x01100000 && data.size() == 4);
            assert(std::all_of(data.begin(),data.end(),[](auto b){return b==0;}));
        }
        return advance();
    };
    assert(fsu101::upload_gray_gamma(110, status, control, write) == (fail_at ? 31u : 0u));
    assert(step == (fail_at ? fail_at : 15));
    assert(fsu101::upload_gray_gamma(110, [](auto& s){s=1;return 0u;}, control, write) == 170);
}

void page()
{
    using namespace fsu101;
    constexpr std::array<unsigned,10> regs{0x41,0x40,0x41,0x40,0x41,0x40,0x42,0x43,0x44,0x45};
    constexpr std::array<unsigned,10> replies{0xcd,0xf2,0xc5,0x72,0xa5,0x73,0,0,0x8b,0xa8};
    unsigned n=0, pauses=0;
    auto read = [&](unsigned reg, std::uint8_t& v) {
        assert(n < regs.size() && regs[n]==reg);
        auto setup = register_read(reg);
        assert(setup.type==0xc0 && setup.request==4 && setup.value==0x8e && setup.index==256*reg+0x22);
        v = replies[n++];
        return 0u;
    };
    assert(wait_page_data(read,[&](){++pauses;return 0u;})==0 && n==10 && pauses==2);
    auto empty = [](unsigned r, std::uint8_t& v){v = r==0x41 ? 0xc5 : 0x72; return 0u;};
    assert(wait_page_data(empty,[](){return 1460u;})==1460);
    assert(wait_page_data(empty,[](){return 1223u;})==1223);
    unsigned retries = 0;
    auto late_count = [&](unsigned reg, std::uint8_t& v) {
        v = (reg == 0x40) ? 0x20 : (reg == 0x45 && retries == 1);
        return 0u;
    };
    assert(wait_page_data(late_count,[&](){return ++retries == 1 ? 0u : 1460u;}) == 0 && retries == 1);
    auto finished = [](unsigned reg, std::uint8_t& v) {
        v = reg == 0x41 ? 0x50 : 0x20;
        return 0u;
    };
    assert(wait_page_data(finished,[](){return 1460u;}) == 38);
    assert(wait_page_data([](auto,auto&){return 5u;},[](){return 0u;})==5);
    assert(wait_page_data([](auto,auto& v){v=0;return 0u;},[](){return 0u;})==21);
    assert(wait_page_data(finished,[](){return 1223u;}) == 1223);
    unsigned cycle=0;
    auto transition = [&](unsigned reg,std::uint8_t& v) {
        v=reg==0x40 ? 0x70 : reg==0x41 ? (cycle ? 0x90 : 0xd0) : 0;
        return 0u;
    };
    assert(wait_page_data(transition,[&](){++cycle;return 0u;})==0 && cycle==1);
    std::vector<std::uint8_t> pixels(2550*3301);
    unsigned chunks = 0;
    auto batch = [&](auto block){
        assert(block.size() == (chunks < 33 ? 255000u : 2550u));
        assert(block.data() == pixels.data() + 255000u * chunks);
        ++chunks;
        return 0u;
    };
    assert(collect_gray_rows(pixels,2550,batch,[](){return false;})==0 && chunks==34);
    chunks=0;
    assert(collect_gray_rows(pixels,2550,batch,[&](){return chunks==1;})==1223 && chunks==1);
    assert(collect_gray_rows(pixels,2550,[](auto){return 13u;},[](){return false;})==13);
}
}

int main(int argc, char** argv)
{
    assert(argc == 1 || argc == 2);
#ifdef _WIN32
    // This callback stands at the DeviceIoControl boundary on the Windows runner.
    std::array<std::uint8_t,8> header = fsu101::memory_header(0x10000000, 255000);
    assert(fsu101::vendor_ioctl(fsu101::memory_select(false), header,
        [&](DWORD code, IO_BLOCK_EX* req, DWORD in_bytes, void* out, DWORD length, DWORD&) -> DWORD {
            assert(code == static_cast<DWORD>(IOCTL_SEND_USB_REQUEST) && in_bytes == sizeof(*req));
            assert(req->bRequest==0x82 && req->uOffset==0x82 && req->uIndex==0);
            assert(req->bmRequestType==0x40 && !req->fTransferDirectionIn);
            assert(req->pbyData==out && out==header.data() && length==8 && req->uLength==8);
            return ERROR_SUCCESS;
        }) == ERROR_SUCCESS);
    std::array<std::uint8_t,2> reg{};
    assert(fsu101::vendor_ioctl(fsu101::register_read(0x41), reg,
        [](DWORD, IO_BLOCK_EX* req, DWORD, void*, DWORD, DWORD& bytes) -> DWORD {
            assert(req->bRequest==4 && req->uOffset==0x8e && req->uIndex==0x4122 && req->fTransferDirectionIn);
            bytes=1;
            return ERROR_SUCCESS;
        }) == ERROR_INVALID_DATA);
#endif
    for (unsigned raw=0; raw<256; ++raw) {
        auto key=fsu101::button_state(static_cast<std::uint8_t>(raw));
        assert((key==fsu101::Button::start)==(raw==0x54 || raw==0x74));
        assert((key==fsu101::Button::stop)==(raw==0x1c || raw==0x3c));
    }
    fsu101::StartPress start;
    using fsu101::Button;
    assert(!start.update(Button::start) && !start.update(Button::released));
    assert(start.update(Button::start) && !start.update(Button::start));
    assert(!start.update(Button::released) && start.update(Button::start));
    profiles(argc == 2 ? argv[1] : "");
    for (unsigned fail=0; fail<=15; ++fail) test_upload(fail);
    test_staging();
    page();
}
