// Windows'ta bir testin içindeki çökmeyi (erişim ihlali, geçersiz komut, sıfıra bölme) okunur kılar.
// GoogleTest SEH istisnasını yakalayıp yalnız "SEH exception 0xc0000005" yazar ve yığın vermez; CI
// yalnız Windows'ta koştuğu için Linux'ta görünmeyen bir çökme o satırdan öteye izlenemezdi.
// Vektörlü istisna işleyicisi (VEH) SEH çerçevelerinden önce çağrılır: çalışan testin adını, hatalı
// adresi, modül + RVA'yı ve DbgHelp ile simgelenmiş yığını stderr'e basar, sonra istisnayı olduğu gibi
// GoogleTest'e bırakır. Simge adları için photon_tests /DEBUG ile bağlanır (tests/CMakeLists.txt).
#if defined(_WIN32) && defined(_M_X64)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// dbghelp.h windows.h'den sonra gelmeli.
#include <dbghelp.h>

#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>

namespace {

bool fatalCode(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    case EXCEPTION_DATATYPE_MISALIGNMENT:
    case EXCEPTION_IN_PAGE_ERROR:
        return true;
    default:
        return false;
    }
}

void printAddress(HANDLE proc, DWORD64 pc, int index) {
    char module[MAX_PATH] = "?";
    DWORD64 base = SymGetModuleBase64(proc, pc);
    if (base) {
        GetModuleFileNameA(reinterpret_cast<HMODULE>(base), module, MAX_PATH);
        if (const char* slash = std::strrchr(module, '\\')) std::memmove(module, slash + 1, std::strlen(slash));
    }
    alignas(SYMBOL_INFO) char storage[sizeof(SYMBOL_INFO) + 512] = {};
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(storage);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 511;
    DWORD64 displacement = 0;
    const bool named = SymFromAddr(proc, pc, &displacement, sym) != FALSE;
    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof(line);
    DWORD lineDisp = 0;
    const bool hasLine = SymGetLineFromAddr64(proc, pc, &lineDisp, &line) != FALSE;
    std::fprintf(stderr, "  #%02d %s+0x%llx  %s+0x%llx", index, module,
                 static_cast<unsigned long long>(base ? pc - base : pc), named ? sym->Name : "?",
                 static_cast<unsigned long long>(displacement));
    if (hasLine) std::fprintf(stderr, "  (%s:%lu)", line.FileName, line.LineNumber);
    std::fprintf(stderr, "\n");
}

LONG CALLBACK reportCrash(EXCEPTION_POINTERS* ep) {
    const EXCEPTION_RECORD& rec = *ep->ExceptionRecord;
    if (!fatalCode(rec.ExceptionCode)) return EXCEPTION_CONTINUE_SEARCH;
    static volatile LONG reports = 0;
    if (InterlockedIncrement(&reports) > 4) return EXCEPTION_CONTINUE_SEARCH;

    const ::testing::TestInfo* test = ::testing::UnitTest::GetInstance()->current_test_info();
    std::fprintf(stderr, "\n*** Crash: exception 0x%08lx in test %s.%s at %p\n", rec.ExceptionCode,
                 test ? test->test_suite_name() : "?", test ? test->name() : "?", rec.ExceptionAddress);
    if (rec.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec.NumberParameters >= 2) {
        const ULONG_PTR kind = rec.ExceptionInformation[0];
        std::fprintf(stderr, "*** %s address 0x%llx\n", kind == 0 ? "read of" : kind == 1 ? "write to" : "DEP at",
                     static_cast<unsigned long long>(rec.ExceptionInformation[1]));
    }

    HANDLE proc = GetCurrentProcess();
    static bool symbolsReady = false;
    if (!symbolsReady) {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS);
        symbolsReady = SymInitialize(proc, nullptr, TRUE) != FALSE;
    }
    CONTEXT ctx = *ep->ContextRecord;
    // Geçersiz bir işlev işaretçisine (ör. NULL) yapılan çağrı: komut adresi hiçbir modülde değildir
    // ve açma bilgisi yoktur, StackWalk64 ilk adımda durur. Çağrı dönüş adresini yığına itmiştir;
    // oradan, çağıran çerçeveden yürünür.
    if (symbolsReady && rec.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && SymGetModuleBase64(proc, ctx.Rip) == 0 &&
        ctx.Rsp) {
        ctx.Rip = *reinterpret_cast<const DWORD64*>(ctx.Rsp);
        ctx.Rsp += sizeof(DWORD64);
        std::fprintf(stderr, "*** Call through an invalid function pointer; walking from the caller.\n");
    }
    STACKFRAME64 frame{};
    frame.AddrPC.Offset = ctx.Rip;
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = ctx.Rbp;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = ctx.Rsp;
    frame.AddrStack.Mode = AddrModeFlat;
    std::fprintf(stderr, "*** Stack:\n");
    for (int i = 0; i < 40; ++i) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, GetCurrentThread(), &frame, &ctx, nullptr,
                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr) ||
            frame.AddrPC.Offset == 0)
            break;
        printAddress(proc, frame.AddrPC.Offset, i);
    }
    std::fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}

const PVOID kHandler = AddVectoredExceptionHandler(1, reportCrash);

} // namespace

#endif
