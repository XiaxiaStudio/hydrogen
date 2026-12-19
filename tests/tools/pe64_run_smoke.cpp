// Build a tiny runnable PE32+ console executable with the Hydrogen PE64 writer
// so that the import directory / IAT / FF 25 stubs / Win64 ABI entry can be
// validated on a real Windows host (not just structurally).
//
// The generated image imports three KERNEL32.dll functions:
//   GetStdHandle(STD_OUTPUT_HANDLE)  -> handle
//   WriteFile(handle, msg, len, &written, NULL)
//   ExitProcess(exit_code)
// It writes one line to stdout and terminates with the requested exit code
// (default 7 so the exit status itself proves the call reached ExitProcess).
//
// Build & run locally:
//   g++ -std=gnu++20 -O1 -Isrc tests/tools/pe64_run_smoke.cpp src/pe64.cpp \
//       -o build/pe64_run_smoke
//   ./build/pe64_run_smoke --out /tmp/pe64_hello.exe --exit-code 7
// Then copy the .exe to a Windows host (see tests/tools/remote_run.py for the
// SSH file-capture protocol) and run it; expected stdout:
//   Hello from PE64 on Windows!
// and exit code 7.
//
// This is a verification tool for the PE64 writer, not part of the H compiler.
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "pe64.hpp"

namespace {

void put32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
    b[off + 0] = static_cast<uint8_t>(v & 0xFF);
    b[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    b[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    b[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

void putBytes(std::vector<uint8_t>& b, size_t off, const std::vector<uint8_t>& src) {
    std::memcpy(b.data() + off, src.data(), src.size());
}

}  // namespace

int main(int argc, char** argv) {
    std::string outPath = "pe64_hello.exe";
    std::string msg = "Hello from PE64 on Windows!\n";
    int exitCode = 7;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--out" && i + 1 < argc) {
            outPath = argv[++i];
        } else if (a == "--exit-code" && i + 1 < argc) {
            exitCode = std::stoi(argv[++i]);
        } else if (a == "--message" && i + 1 < argc) {
            msg = argv[++i];
        } else {
            std::cerr << "usage: pe64_run_smoke [--out PATH] [--exit-code N] [--message TEXT]\n";
            return 2;
        }
    }

    // .text layout: three 8-byte FF 25 import stubs followed by the entry code.
    constexpr uint32_t kStubGetStdHandle = 0x00;
    constexpr uint32_t kStubWriteFile = 0x08;
    constexpr uint32_t kStubExitProcess = 0x10;
    constexpr uint32_t kEntry = 0x18;

    std::vector<uint8_t> text(0x80, 0xCC);
    // Each stub is patched by pe64::Layout::importStub anyway; seed with the
    // canonical FF 25 00 00 00 00 + two NOPs so unpatched code is obvious.
    for (uint32_t off : {kStubGetStdHandle, kStubWriteFile, kStubExitProcess}) {
        const uint8_t stub[8] = {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00, 0x90, 0x90};
        std::memcpy(text.data() + off, stub, sizeof stub);
    }
    // Hand-assembled entry (Win64 ABI):
    //   sub rsp, 0x48                    ; shadow space + 5th arg + locals (16B aligned)
    //   mov ecx, -11                     ; STD_OUTPUT_HANDLE
    //   call stub_GetStdHandle           ; rax = handle
    //   mov rcx, rax
    //   lea rdx, [rip + msg]
    //   mov r8d, len(msg)
    //   lea r9, [rsp + 0x28]             ; &written
    //   mov qword [rsp + 0x20], 0        ; lpOverlapped = NULL
    //   call stub_WriteFile
    //   mov ecx, exitCode
    //   call stub_ExitProcess
    std::vector<uint8_t> entry;
    auto emit = [&](std::initializer_list<uint8_t> bytes) {
        entry.insert(entry.end(), bytes.begin(), bytes.end());
    };
    emit({0x48, 0x83, 0xEC, 0x48});                          // sub rsp, 0x48
    emit({0xB9, 0xF5, 0xFF, 0xFF, 0xFF});                    // mov ecx, -11
    const size_t callGetStdHandle = entry.size();            // E8 rel32
    emit({0xE8, 0x00, 0x00, 0x00, 0x00});
    emit({0x48, 0x89, 0xC1});                                // mov rcx, rax
    const size_t leaMsg = entry.size();                      // 48 8D 15 disp32
    emit({0x48, 0x8D, 0x15, 0x00, 0x00, 0x00, 0x00});
    const uint32_t msgLen = static_cast<uint32_t>(msg.size());
    emit({0x41, 0xB8,
          static_cast<uint8_t>(msgLen & 0xFF),
          static_cast<uint8_t>((msgLen >> 8) & 0xFF),
          static_cast<uint8_t>((msgLen >> 16) & 0xFF),
          static_cast<uint8_t>((msgLen >> 24) & 0xFF)});     // mov r8d, len
    emit({0x4C, 0x8D, 0x4C, 0x24, 0x28});                    // lea r9, [rsp+0x28]
    emit({0x48, 0xC7, 0x44, 0x24, 0x20, 0x00, 0x00, 0x00, 0x00});  // [rsp+0x20] = 0
    const size_t callWriteFile = entry.size();
    emit({0xE8, 0x00, 0x00, 0x00, 0x00});
    const uint32_t code = static_cast<uint32_t>(exitCode);
    emit({0xB9,
          static_cast<uint8_t>(code & 0xFF),
          static_cast<uint8_t>((code >> 8) & 0xFF),
          static_cast<uint8_t>((code >> 16) & 0xFF),
          static_cast<uint8_t>((code >> 24) & 0xFF)});       // mov ecx, exitCode
    const size_t callExitProcess = entry.size();
    emit({0xE8, 0x00, 0x00, 0x00, 0x00});
    if (kEntry + entry.size() > text.size()) {
        std::cerr << "internal error: entry code exceeds .text\n";
        return 1;
    }
    std::memcpy(text.data() + kEntry, entry.data(), entry.size());

    std::vector<uint8_t> rdata(msg.begin(), msg.end());
    rdata.push_back(0);

    pe64::Builder b;
    const pe64::SectionId textId = b.addSection(".text", pe64::kTextCharacteristics, text);
    const pe64::SectionId rdataId = b.addSection(".rdata", pe64::kRdataCharacteristics, rdata);
    b.addImports("KERNEL32.dll", {"GetStdHandle", "WriteFile", "ExitProcess"});
    b.setEntry(textId, kEntry);
    pe64::Layout layout = b.plan();

    const uint32_t textRva = layout.sectionRva(".text");
    const uint32_t rdataRva = layout.sectionRva(".rdata");
    std::vector<uint8_t>& codeBytes = b.sectionData(textId);
    auto patchStub = [&](uint32_t off, const char* fn) {
        const auto stub = layout.importStub(textRva + off, "KERNEL32.dll", fn);
        std::copy(stub.begin(), stub.end(), codeBytes.begin() + static_cast<std::ptrdiff_t>(off));
    };
    patchStub(kStubGetStdHandle, "GetStdHandle");
    patchStub(kStubWriteFile, "WriteFile");
    patchStub(kStubExitProcess, "ExitProcess");

    auto patchRel32 = [&](uint32_t instrOff, uint32_t targetRva) {
        const uint32_t nextRva = textRva + instrOff + 5;
        const int32_t rel = static_cast<int32_t>(targetRva - nextRva);
        put32(codeBytes, instrOff + 1, static_cast<uint32_t>(rel));
    };
    patchRel32(kEntry + static_cast<uint32_t>(callGetStdHandle), textRva + kStubGetStdHandle);
    patchRel32(kEntry + static_cast<uint32_t>(callWriteFile), textRva + kStubWriteFile);
    patchRel32(kEntry + static_cast<uint32_t>(callExitProcess), textRva + kStubExitProcess);

    // lea rdx, [rip + msg]: RIP after the instruction = textRva + leaOff + 7.
    const uint32_t leaInstrRva = textRva + kEntry + static_cast<uint32_t>(leaMsg);
    const int32_t disp = static_cast<int32_t>(rdataRva - (leaInstrRva + 7));
    put32(codeBytes, kEntry + leaMsg + 3, static_cast<uint32_t>(disp));

    const pe64::Image image = b.build();
    std::ofstream out(outPath, std::ios::binary);
    if (!out) {
        std::cerr << "cannot write " << outPath << "\n";
        return 1;
    }
    out.write(reinterpret_cast<const char*>(image.bytes.data()),
              static_cast<std::streamsize>(image.bytes.size()));
    if (!out) {
        std::cerr << "write failed: " << outPath << "\n";
        return 1;
    }
    std::cout << "wrote " << outPath << " (" << image.bytes.size() << " bytes, entry RVA 0x"
              << std::hex << layout.entryRva << std::dec << ", exit code " << exitCode << ")\n";
    return 0;
}
