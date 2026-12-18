// rt_json_test.cpp -- standalone self-test for the native JSON runtime
// (src/native_rt_json.{hpp,cpp}).
//
// The program assembles two native AArch64 ELFs from the runtime modules:
//
//   1. "builtins": a hand-written reproduction of tests/run/json_builtins.hy
//      that calls only the emitted h_rt_json_* labels.  Its stdout is compared
//      byte-for-byte with tests/run/json_builtins.out (run from the repo root).
//   2. "trace": a wide-coverage trace that exercises constructors, parsing
//      (including every parser error message and byte position), string
//      escaping, unicode/surrogates, pretty/compact output, equality,
//      predicates, accessors, get/at/len, clone independence, deep nesting,
//      ABI preservation of x19-x28/SP and known float-formatting limits.
//
// Expected output for the trace is generated with the C++ reference
// implementation in runtime/h_runtime.hpp (JsonParser / Json / json_write_value)
// for every case where the reference and the native module are specified to
// agree; float cases whose representation is a documented limitation are
// checked against the module's specified algorithm instead.  The test aborts
// with a harness error if a case that should agree with std::to_chars does not.
//
// Build & run (from the repository root):
//   g++ -std=gnu++20 -O1 -Isrc tests/tools/rt_json_test.cpp
//       src/native_rt_json.cpp src/native_rt_map.cpp src/native_rt_str.cpp
//       src/native_rt_float.cpp src/native_runtime.cpp src/arm64.cpp
//       -o /tmp/rt_json_test && /tmp/rt_json_test
//
// Coverage summary:
//   * Constructors: null/bool (normalization)/int (including INT64_MIN)/
//     float/string/array/object; array & object copy semantics.
//   * Parse successes: objects, arrays, numbers (int/float/exponent/range
//     boundaries), strings (all escapes, \uXXXX, surrogate pairs, embedded
//     NUL, raw UTF-8), duplicate keys, whitespace, 512-level nesting.
//   * Parse errors: every JsonParser message plus exact reported byte offset,
//     including post-consumption offsets for control chars / bad hex digits /
//     leading zero / invalid fraction / invalid exponent, trailing characters,
//     malformed literals, unterminated arrays/objects, unexpected chars
//     (including raw 0x01 and NUL bytes), nesting too deep (513 levels, with
//     and without whitespace before the failing value).
//   * Stringify: compact and 2-space pretty layouts, byte-sorted object keys,
//     string escaping (all C0 controls, quotes, backslash, UTF-8 pass-through,
//     embedded NUL), integer formatting, floats (0.0, -0.0, 3.5, 1e20, 1e-5,
//     inf/-inf/NaN -> null), alias labels h_rt_json_to_string/to_pretty.
//   * Equality: tag strictness (Int != Float), NaN != NaN (including a node
//     compared with itself), -0.0 == 0.0, key-order-independent objects,
//     nested arrays/objects, unequal lengths/values.
//   * Predicates is_* and accessors as_* (Float accepts Int via scvtf, including
//     rounding of 2^53+1 and INT64_MIN), get/at bounds & kinds, len for all
//     kinds (String len in bytes), Option None payload == 0.
//   * Clone independence for json_array, json_object, as_array and as_object
//     (plus shallow element sharing).
//   * ABI: x19-x28 and SP preserved across every public h_rt_json_* label.
//   * Known limitations (asserted as specified behaviour, reported separately):
//     %.15g float formatting vs std::to_chars, and h_rt_str_parse_float
//     rejecting underflow/subnormal tokens like 1e-400 / 1e-323.

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "arm64.hpp"
#include "../../runtime/h_runtime.hpp"
#include "native_rt_float.hpp"
#include "native_rt_json.hpp"
#include "native_rt_map.hpp"
#include "native_rt_str.hpp"
#include "native_runtime.hpp"

using namespace a64;

namespace {

// ---------------------------------------------------------------------------
// Reference helpers (runtime/h_runtime.hpp) and the module's specified
// float-formatting algorithm.
// ---------------------------------------------------------------------------
std::string our_float_str(double v) {
    if (!std::isfinite(v)) return "null";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.15g", v);
    std::string s(buf);
    if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
        s.find('E') == std::string::npos) {
        s += ".0";
    }
    return s;
}

// True when the reference json_number_to_string agrees with our_float_str on
// every Float contained in j (recursively).  Cases used for byte-for-byte
// reference comparison must satisfy this.
bool floats_agree(const h::Json& j) {
    switch (j.kind) {
        case h::Json::Kind::Float:
            return h::json_number_to_string(j.f) == our_float_str(j.f);
        case h::Json::Kind::Array:
            for (auto& e : *j.arr)
                if (!floats_agree(e)) return false;
            return true;
        case h::Json::Kind::Object:
            for (auto& kv : *j.obj)
                if (!floats_agree(kv.second)) return false;
            return true;
        default:
            return true;
    }
}

void requireFloatAgreement(const std::string& name, const h::Json& j) {
    if (!floats_agree(j)) {
        std::cerr << "HARNESS BUG: float formatting diverges between reference and "
                     "module in case '"
                  << name << "'\n";
        std::exit(2);
    }
}

uint64_t dbits(double d) {
    uint64_t b = 0;
    std::memcpy(&b, &d, sizeof(b));
    return b;
}

std::string escape_visible(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c == '\\') out += "\\\\";
        else if (c < 0x20 || c >= 0x7f) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\x%02x", static_cast<unsigned>(c));
            out += buf;
        } else out.push_back(static_cast<char>(c));
    }
    return out;
}

void reportDiff(const std::string& expected, const std::string& actual) {
    size_t n = std::min(expected.size(), actual.size());
    size_t i = 0;
    while (i < n && expected[i] == actual[i]) ++i;
    std::cout << "MISMATCH at byte " << i << " (expected " << expected.size()
              << " bytes, got " << actual.size() << " bytes)\n";
    size_t lo = i > 40 ? i - 40 : 0;
    std::cout << "  expected: [" << escape_visible(expected.substr(lo, std::min<size_t>(120, expected.size() - lo)))
              << "]\n";
    std::cout << "  actual:   [" << escape_visible(actual.substr(lo, std::min<size_t>(120, actual.size() - lo)))
              << "]\n";
}

// ---------------------------------------------------------------------------
// Code emission helpers
// ---------------------------------------------------------------------------
void saveRegs(Asm& a, const std::vector<int>& regs) {
    a.stpPre(X29, X30, SP, -16);
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    if (bytes > 0) {
        a.subi(SP, SP, static_cast<uint32_t>(bytes));
        for (size_t i = 0; i < regs.size(); ++i)
            a.str(regs[i], SP, static_cast<uint32_t>(i * 8));
    }
}

void restoreRegs(Asm& a, const std::vector<int>& regs) {
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    if (bytes > 0) {
        for (size_t i = 0; i < regs.size(); ++i)
            a.ldr(regs[i], SP, static_cast<uint32_t>(i * 8));
        a.addi(SP, SP, static_cast<uint32_t>(bytes));
    }
    a.ldpPost(X29, X30, SP, 16);
}

// ---------------------------------------------------------------------------
// Shared global slots used by the emitted test programs (zero-initialized).
// ---------------------------------------------------------------------------
const std::vector<std::string> kTraceGlobals = {
    "g_res",    "g_res2",   "g_node",  "g_node2",   "g_opt",      "g_tmp",
    "g_val",    "g_map",    "g_map2",  "g_arr",     "g_arr2",     "g_built",
    "g_other",  "g_sum",    "g_abi_node", "g_abi_arrnode", "g_abi_arr",
    "g_abi_map", "g_sp_before", "g_abi_mismatch",
};

// ---------------------------------------------------------------------------
// Trace test builder
// ---------------------------------------------------------------------------
struct TB {
    Asm& a;
    std::string expected;
    std::string limitations;  // informational list of reference divergences

    explicit TB(Asm& asm_) : a(asm_) {}

    // ---- memory helpers -------------------------------------------------
    void store(const std::string& g, int reg) {
        a.movAbs(X9, g);
        a.str(reg, X9, 0);
    }
    void load(int reg, const std::string& g) {
        a.movAbs(X9, g);
        a.ldr(reg, X9, 0);
    }
    void loadStr(int reg, const std::string& lbl) {
        a.movAbs(reg, lbl);
        a.addi(reg, reg, 8);
    }
    std::string strLbl(const std::string& s) { return a.addString(s); }

    // ---- output helpers -------------------------------------------------
    void printLit(const std::string& s) {
        std::string lbl = a.addString(s);
        a.movAbs(X0, lbl);
        a.addi(X0, X0, 8);
        a.bl("h_rt_print_str");
    }
    void printStrReg(int reg) { a.mov(X0, reg); a.bl("h_rt_print_str"); }
    void printIntReg(int reg) { a.mov(X0, reg); a.bl("h_rt_print_int"); }
    void printBoolReg(int reg) { a.mov(X0, reg); a.bl("h_rt_print_bool"); }

    // ---- parse helpers --------------------------------------------------
    void parseG(const std::string& g, const std::string& input) {
        std::string lbl = a.addString(input);
        loadStr(X0, lbl);
        a.bl("h_rt_json_parse");
        store(g, X0);
    }
    // Parse input and store the Ok payload node (assumes the input is valid).
    void parseToNode(const std::string& input, const std::string& g) {
        parseG("g_res", input);
        load(X10, "g_res");
        a.ldr(X0, X10, 8);
        store(g, X0);
    }

    // Emits a parse + print block producing:
    //   name=OK <compact stringify>\n   or   name=ERR <message>\n
    void emitParsePrint(const std::string& name, const std::string& input) {
        parseG("g_res", input);
        printLit(name + "=");
        load(X10, "g_res");
        a.ldr(X11, X10, 0);
        std::string okL = a.newLabel("pc_ok");
        std::string doneL = a.newLabel("pc_done");
        a.cbz(X11, okL);
        printLit("ERR ");
        load(X10, "g_res");
        a.ldr(X0, X10, 8);
        a.bl("h_rt_print_str");
        a.b(doneL);
        a.bind(okL);
        printLit("OK ");
        load(X10, "g_res");
        a.ldr(X0, X10, 8);
        a.bl("h_rt_json_stringify");
        a.bl("h_rt_print_str");
        a.bind(doneL);
        printLit("\n");
    }

    // Parse case compared byte-for-byte against the C++ reference parser.
    void parseCase(const std::string& name, const std::string& input) {
        emitParsePrint(name, input);
        auto r = h::json_parse(input);
        if (r.is_ok()) {
            h::Json j = r.unwrap();
            requireFloatAgreement(name, j);
            expected += name + "=OK " + j.to_string() + "\n";
        } else {
            expected += name + "=ERR " + r.unwrap_err() + "\n";
        }
    }

    // Parse case with an expected line supplied by the caller (used for
    // documented divergences such as float underflow).
    void parseCaseCustom(const std::string& name, const std::string& input,
                         const std::string& expectedLine) {
        emitParsePrint(name, input);
        expected += expectedLine + "\n";
    }

    // Pretty-print case: optional spaces around to make newlines unambiguous.
    void prettyCase(const std::string& name, const std::string& input) {
        parseG("g_res", input);
        printLit(name + "<<<\n");
        load(X10, "g_res");
        a.ldr(X11, X10, 0);
        std::string okL = a.newLabel("pp_ok");
        std::string doneL = a.newLabel("pp_done");
        a.cbz(X11, okL);
        printLit("ERR ");
        load(X10, "g_res");
        a.ldr(X0, X10, 8);
        a.bl("h_rt_print_str");
        a.b(doneL);
        a.bind(okL);
        load(X10, "g_res");
        a.ldr(X0, X10, 8);
        a.bl("h_rt_json_stringify_pretty");
        a.bl("h_rt_print_str");
        a.bind(doneL);
        printLit("\n>>>\n");
        auto r = h::json_parse(input);
        if (!r.is_ok()) {
            expected += name + "<<<\nERR " + r.unwrap_err() + "\n>>>\n";
        } else {
            h::Json j = r.unwrap();
            requireFloatAgreement(name, j);
            expected += name + "<<<\n" + j.to_pretty() + "\n>>>\n";
        }
    }

    // Emits: name=<compact stringify of node global>\n ; caller passes expected.
    void stringifyNode(const std::string& name, const std::string& nodeG,
                       const std::string& exp) {
        printLit(name + "=");
        load(X0, nodeG);
        a.bl("h_rt_json_stringify");
        a.bl("h_rt_print_str");
        printLit("\n");
        expected += name + "=" + exp + "\n";
    }

    // ---- constructor cases ----------------------------------------------
    void nullCase(const std::string& name) {
        a.bl("h_rt_json_null");
        store("g_node", X0);
        stringifyNode(name, "g_node", "null");
    }
    void boolCase(const std::string& name, uint64_t in) {
        a.movImm(X0, in);
        a.bl("h_rt_json_bool");
        store("g_node", X0);
        stringifyNode(name, "g_node", in ? "true" : "false");
    }
    void intCase(const std::string& name, int64_t v) {
        a.movImm(X0, static_cast<uint64_t>(v));
        a.bl("h_rt_json_int");
        store("g_node", X0);
        stringifyNode(name, "g_node", std::to_string(v));
    }
    void floatCase(const std::string& name, uint64_t bits) {
        a.movImm(X0, bits);
        a.bl("h_rt_json_float");
        store("g_node", X0);
        double dv = 0.0;
        std::memcpy(&dv, &bits, sizeof(dv));
        stringifyNode(name, "g_node", our_float_str(dv));
    }
    // Float case whose representation differs from std::to_chars (documented).
    void floatCaseLimit(const std::string& name, uint64_t bits) {
        a.movImm(X0, bits);
        a.bl("h_rt_json_float");
        store("g_node", X0);
        double dv = 0.0;
        std::memcpy(&dv, &bits, sizeof(dv));
        std::string ours = our_float_str(dv);
        std::string refs = h::json_number_to_string(dv);
        limitations += "  " + name + ": module=\"" + ours + "\" reference=\"" +
                       refs + "\" (double bits 0x" + [&] {
                           char b[32];
                           std::snprintf(b, sizeof(b), "%016llx",
                                         static_cast<unsigned long long>(bits));
                           return std::string(b);
                       }() + ")\n";
        stringifyNode(name, "g_node", ours);
    }
    void stringCase(const std::string& name, const std::string& s) {
        std::string lbl = a.addString(s);
        loadStr(X0, lbl);
        a.bl("h_rt_json_string");
        store("g_node", X0);
        h::Json ref = h::Json::make_string(s);
        stringifyNode(name, "g_node", ref.to_string());
    }

    // ---- equality cases --------------------------------------------------
    void eqCase(const std::string& name, const std::string& aIn,
                const std::string& bIn) {
        parseG("g_res", aIn);
        parseG("g_res2", bIn);
        load(X10, "g_res");
        a.ldr(X0, X10, 8);
        load(X10, "g_res2");
        a.ldr(X1, X10, 8);
        a.bl("h_rt_json_eq");
        store("g_tmp", X0);
        printLit(name + "=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_bool");
        printLit("\n");
        auto ra = h::json_parse(aIn);
        auto rb = h::json_parse(bIn);
        if (!ra.is_ok() || !rb.is_ok()) {
            std::cerr << "HARNESS BUG: eqCase input failed to parse: " << name << "\n";
            std::exit(2);
        }
        requireFloatAgreement(name, ra.unwrap());
        requireFloatAgreement(name, rb.unwrap());
        bool eq = (ra.unwrap() == rb.unwrap());
        expected += name + "=" + (eq ? "true" : "false") + "\n";
    }

    void eqNodesCase(const std::string& name, const std::string& gA,
                     const std::string& gB, bool exp) {
        load(X0, gA);
        load(X1, gB);
        a.bl("h_rt_json_eq");
        store("g_tmp", X0);
        printLit(name + "=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_bool");
        printLit("\n");
        expected += name + "=" + (exp ? "true" : "false") + "\n";
    }

    // ---- predicate mask --------------------------------------------------
    void isMaskCase(const std::string& name, const std::string& nodeG, int tag) {
        static const char* names[7] = {
            "h_rt_json_is_null",  "h_rt_json_is_bool",  "h_rt_json_is_int",
            "h_rt_json_is_float", "h_rt_json_is_string", "h_rt_json_is_array",
            "h_rt_json_is_object",
        };
        a.movz(X22, 0);
        for (int i = 0; i < 7; ++i) {
            load(X0, nodeG);
            a.bl(names[i]);
            if (i == 0) {
                a.mov(X22, X0);
            } else {
                a.movz(X9, static_cast<uint16_t>(i));
                a.lslv(X0, X0, X9);
                a.orr(X22, X22, X0);
            }
        }
        store("g_tmp", X22);
        printLit(name + "=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += name + "=" + std::to_string(1 << tag) + "\n";
    }

    // ---- option checks (Option layout: [0]=tag 0 Some / 1 None, [8]=payload)
    void checkNoneWith(const std::string& name,
                       const std::function<void()>& emitCall) {
        emitCall();
        store("g_opt", X0);
        load(X10, "g_opt");
        a.ldr(X11, X10, 0);
        a.ldr(X12, X10, 8);
        a.movz(X13, 1);
        a.cmp(X11, X13);
        a.cset(X14, EQ);
        a.cmpi(X12, 0);
        a.cset(X15, EQ);
        a.and_(X14, X14, X15);
        store("g_tmp", X14);
        printLit(name + "=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_bool");
        printLit("\n");
        expected += name + "=true\n";
    }

    void checkSomeBitsWith(const std::string& name,
                           const std::function<void()>& emitCall, uint64_t exp) {
        emitCall();
        store("g_opt", X0);
        load(X10, "g_opt");
        a.ldr(X11, X10, 0);
        a.ldr(X12, X10, 8);
        a.cmpi(X11, 0);
        a.cset(X14, EQ);
        a.movImm(X13, exp);
        a.cmp(X12, X13);
        a.cset(X15, EQ);
        a.and_(X14, X14, X15);
        store("g_tmp", X14);
        printLit(name + "=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_bool");
        printLit("\n");
        expected += name + "=true\n";
    }

    void checkSomeStrWith(const std::string& name,
                          const std::function<void()>& emitCall,
                          const std::string& expStr) {
        emitCall();
        store("g_opt", X0);
        std::string lbl = a.addString(expStr);
        load(X10, "g_opt");
        a.ldr(X11, X10, 0);
        a.ldr(X12, X10, 8);
        a.cmpi(X11, 0);
        a.cset(X14, EQ);
        a.mov(X0, X12);
        loadStr(X1, lbl);
        a.bl("h_rt_str_eq");  // x0 = 0/1
        a.mov(X15, X0);
        a.and_(X14, X14, X15);
        store("g_tmp", X14);
        printLit(name + "=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_bool");
        printLit("\n");
        expected += name + "=true\n";
    }

    // Some(Json node): prints name=<compact stringify of payload>.
    void checkSomeJsonWith(const std::string& name,
                           const std::function<void()>& emitCall,
                           const std::string& expStr) {
        emitCall();
        store("g_opt", X0);
        printLit(name + "=");
        load(X10, "g_opt");
        a.ldr(X11, X10, 0);
        std::string bad = a.newLabel("osj_bad");
        std::string done = a.newLabel("osj_done");
        a.cbnz(X11, bad);
        load(X10, "g_opt");
        a.ldr(X0, X10, 8);
        a.bl("h_rt_json_stringify");
        a.bl("h_rt_print_str");
        a.b(done);
        a.bind(bad);
        printLit("BAD");
        a.bind(done);
        printLit("\n");
        expected += name + "=" + expStr + "\n";
    }

    void asNoneCase(const std::string& name, const std::string& nodeG,
                    const std::string& asLabel) {
        checkNoneWith(name, [&] {
            load(X0, nodeG);
            a.bl(asLabel);
        });
    }
    void asBitsCase(const std::string& name, const std::string& nodeG,
                    const std::string& asLabel, uint64_t exp) {
        checkSomeBitsWith(
            name,
            [&] {
                load(X0, nodeG);
                a.bl(asLabel);
            },
            exp);
    }
    void asStrCase(const std::string& name, const std::string& nodeG,
                   const std::string& asLabel, const std::string& expStr) {
        checkSomeStrWith(
            name,
            [&] {
                load(X0, nodeG);
                a.bl(asLabel);
            },
            expStr);
    }
    void getSomeCase(const std::string& name, const std::string& nodeG,
                     const std::string& key, const std::string& expStr) {
        std::string kl = a.addString(key);
        checkSomeJsonWith(
            name,
            [&] {
                load(X0, nodeG);
                loadStr(X1, kl);
                a.bl("h_rt_json_get");
            },
            expStr);
    }
    void getNoneCase(const std::string& name, const std::string& nodeG,
                     const std::string& key) {
        std::string kl = a.addString(key);
        checkNoneWith(name, [&] {
            load(X0, nodeG);
            loadStr(X1, kl);
            a.bl("h_rt_json_get");
        });
    }
    void atSomeCase(const std::string& name, const std::string& nodeG, int64_t idx,
                    const std::string& expStr) {
        checkSomeJsonWith(
            name,
            [&] {
                load(X0, nodeG);
                a.movImm(X1, static_cast<uint64_t>(idx));
                a.bl("h_rt_json_at");
            },
            expStr);
    }
    void atNoneCase(const std::string& name, const std::string& nodeG, int64_t idx) {
        checkNoneWith(name, [&] {
            load(X0, nodeG);
            a.movImm(X1, static_cast<uint64_t>(idx));
            a.bl("h_rt_json_at");
        });
    }
    void lenCase(const std::string& name, const std::string& nodeG, int64_t exp) {
        load(X0, nodeG);
        a.bl("h_rt_json_len");
        store("g_tmp", X0);
        printLit(name + "=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += name + "=" + std::to_string(exp) + "\n";
    }
    void checkOptTagCase(const std::string& name, const std::string& optG, int64_t tag) {
        load(X10, optG);
        a.ldr(X11, X10, 0);
        a.movImm(X12, static_cast<uint64_t>(tag));
        a.cmp(X11, X12);
        a.cset(X0, EQ);
        store("g_tmp", X0);
        printLit(name + "=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_bool");
        printLit("\n");
        expected += name + "=true\n";
    }
    // Stringify arr[idx] for a raw H Array global.
    void arrElemCase(const std::string& name, const std::string& arrG, int64_t idx,
                     const std::string& expStr) {
        load(X10, arrG);
        a.addi(X10, X10, 16);
        a.movImm(X11, static_cast<uint64_t>(idx));
        a.ldrReg(X0, X10, X11);
        store("g_tmp", X0);
        printLit(name + "=");
        load(X0, "g_tmp");
        a.bl("h_rt_json_stringify");
        a.bl("h_rt_print_str");
        printLit("\n");
        expected += name + "=" + expStr + "\n";
    }

    // ------------------------------------------------------------------
    // Test sections
    // ------------------------------------------------------------------
    void sectionConstructors() {
        nullCase("ctor.null");
        boolCase("ctor.bool0", 0);
        boolCase("ctor.bool1", 1);
        boolCase("ctor.bool7", 7);  // normalized to 1
        intCase("ctor.int0", 0);
        intCase("ctor.intneg", -42);
        intCase("ctor.intmax", INT64_MAX);
        intCase("ctor.intmin", INT64_MIN);
        floatCase("ctor.float0", dbits(0.0));
        floatCase("ctor.floatneg0", dbits(-0.0));
        floatCase("ctor.float1", dbits(1.0));
        floatCase("ctor.float3_5", dbits(3.5));
        floatCase("ctor.float1e20", dbits(1e20));
        floatCase("ctor.float1e_5", dbits(1e-5));
        floatCase("ctor.float0_1", dbits(0.1));
        floatCase("ctor.floatneg2_5", dbits(-2.5));
        floatCase("ctor.float1e15", dbits(1e15));
        floatCase("ctor.float1e16", dbits(1e16));
        floatCase("ctor.float1e100", dbits(1e100));
        floatCase("ctor.float1e_100", dbits(1e-100));
        floatCase("ctor.float123_456", dbits(123.456));
        floatCase("ctor.infn", 0x7FF0000000000000ULL);
        floatCase("ctor.ninf", 0xFFF0000000000000ULL);
        floatCase("ctor.qnan", 0x7FF8000000000000ULL);
        floatCase("ctor.nnan", 0xFFF8000000000000ULL);
        floatCase("ctor.snan", 0x7FF0000000000001ULL);
        stringCase("ctor.str_empty", "");
        stringCase("ctor.str_plain", "plain");
        stringCase("ctor.str_quotes", "a\"b\\c/d");
        stringCase("ctor.str_controls", std::string("\b\f\n\r\t", 5));
        stringCase("ctor.str_c0", std::string("\x00\x01\x07\x0b\x0e\x1f", 6));
        stringCase("ctor.str_nul", std::string("a\0b", 3));
        stringCase("ctor.str_utf8", "h\xc3\xa9 \xf0\x9f\x98\x80");
        stringCase("ctor.str_0x7f", std::string("\x7f", 1));
    }

    void sectionParse() {
        // Basic values and structures.
        parseCase("p.null", "null");
        parseCase("p.true", "true");
        parseCase("p.false", "false");
        parseCase("p.int0", "0");
        parseCase("p.intneg0", "-0");
        parseCase("p.int42", "42");
        parseCase("p.intneg42", "-42");
        parseCase("p.intmax", "9223372036854775807");
        parseCase("p.intmin", "-9223372036854775808");
        parseCase("p.float0", "0.0");
        parseCase("p.floatneg0", "-0.0");
        parseCase("p.float3_5", "3.5");
        parseCase("p.floatneg2_5", "-2.5");
        parseCase("p.float1e20", "1e20");
        parseCase("p.float1e_5", "1e-5");
        parseCase("p.float0_1", "0.1");
        parseCase("p.float1e0", "1e0");
        parseCase("p.float0e0", "0e0");
        parseCase("p.floatneg0e0", "-0e0");
        parseCase("p.float1ep2", "1e+2");
        parseCase("p.float1em2", "1e-2");
        parseCase("p.float123", "123.456");
        parseCase("p.float1e15", "1e15");
        parseCase("p.float1e16", "1e16");
        parseCase("p.float1e100", "1e100");
        parseCase("p.float1em100", "1e-100");
        parseCase("p.empty_arr", "[]");
        parseCase("p.empty_obj", "{}");
        parseCase("p.arr", "[1,2,3]");
        parseCase("p.arr_ws", "  [ 1 , 2 ]  ");
        parseCase("p.arr_nested", "[[],{}]");
        parseCase("p.arr_mixed", "[{\"x\":[1,2,{}]}]");
        parseCase("p.obj_basic", "{\"a\":1,\"b\":2}");
        parseCase("p.obj_dup", "{\"b\":2,\"a\":1,\"b\":3}");
        parseCase("p.obj_emptykey", "{\"\":1}");
        parseCase("p.obj_esc", "{\"a b\":\"c\\\"d\"}");
        parseCase("p.obj_nested", "{\"z\":1,\"a\":{\"y\":[true,null,1.5]}}");
        parseCase("p.ws_nl", "  \t\r\n 42 \n");
        parseCase("p.str_empty", "\"\"");
        parseCase("p.str_plain", "\"hello\"");
        parseCase("p.str_escapes", "\"\\\"\\\\\\/\\b\\f\\n\\r\\t\"");
        parseCase("p.str_unicode", "\"h\\u00e9 \\ud83d\\ude00\"");
        parseCase("p.str_unicode_upper", "\"\\uD83D\\uDE00\"");
        parseCase("p.str_unicode_range",
                  "\"\\u0000\\u0001\\u001f\\u0020\\u007f\\u0080\\u07ff\\u0800\\uffff\"");
        parseCase("p.str_raw_utf8", "\"h\xc3\xa9 \xf0\x9f\x98\x80\"");
        parseCase("p.str_raw_ff", std::string("\"\xff\"", 3));
        parseCase("p.str_raw_mixed", std::string("\"a\x80\xff" "b\"", 5));
        parseCase("p.obj_key_esc", "{\"a\\\"b:c\\\\d\\ne\":1,\"z\":2}");
        parseCase("p.obj_key_ctrl", "{\"a\\u0001b\":true}");
        parseCase("p.str_surrogate_min", "\"\\ud800\\udc00\"");
        parseCase("p.str_surrogate_max", "\"\\udbff\\udfff\"");
        parseCase("p.str_nul_escape", "\"a\\u0000b\"");
        parseCase("p.builtins_text",
                  "{\"name\": \"hydrogen\", \"version\": 1, \"tags\": [\"fast\", "
                  "\"light\"], \"ok\": true, \"nothing\": null, \"pi\": 3.5}");
        parseCase("p.floatneg1e_5", "-1e-5");
        parseCase("p.float1e308", "1e308");
        parseCase("p.float1e_307", "1e-307");
        parseCase("p.floatneg1e_307", "-1e-307");
        parseCase("p.float0ep5", "0e+5");
        parseCase("p.float15digits", "123456789012345");
        parseCase("p.floatneg15digits", "-123456789012345");
        parseCase("p.arr_ws_empty", "[ ]");
        parseCase("p.obj_ws_empty", "{ }");
        parseCase("p.obj_ws_nested", "{ \"a\" : 1 , \"b\" : [ 2 , 3 ] }");
        parseCase("p.obj_nul_key", "{\"a\\u0000b\":1}");
        parseCase("p.obj_esc_equiv_dup", "{\"a\":1,\"\\u0061\":2}");
        parseCase("p.str_all_c0",
                  "\"\\u0000\\u0001\\u0002\\u0003\\u0004\\u0005\\u0006\\u0007"
                  "\\u0008\\u0009\\u000a\\u000b\\u000c\\u000d\\u000e\\u000f"
                  "\\u0010\\u0011\\u0012\\u0013\\u0014\\u0015\\u0016\\u0017"
                  "\\u0018\\u0019\\u001a\\u001b\\u001c\\u001d\\u001e\\u001f\"");
        parseCase("p.obj_utf8_keys",
                  "{\"\xc3\xa9\":1,\"z\":2,\"A\":3,\"\":4,\"a\":5}");
        {
            std::string many = "{";
            for (int i = 0; i < 40; ++i) {
                if (i) many += ',';
                char buf[64];
                std::snprintf(buf, sizeof(buf), "\"k%02d\":%d", 39 - i, i);
                many += buf;
            }
            many += "}";
            parseCase("p.obj_many", many);
            std::string arr = "[";
            for (int i = 0; i < 200; ++i) {
                if (i) arr += ',';
                arr += std::to_string(i);
            }
            arr += "]";
            parseCase("p.arr_many", arr);
            std::string longStr = "\"";
            for (int i = 0; i < 700; ++i) longStr += "ab\\\"cd\\\\ef\\n";
            longStr += "\"";
            parseCase("p.str_long", longStr);
        }

        // --- every parser error message / byte position ---
        parseCase("e.empty", "");
        parseCase("e.ws_only", "   ");
        parseCase("e.lbrace", "{");
        parseCase("e.rbrace", "}");
        parseCase("e.lbracket", "[");
        parseCase("e.rbracket", "]");
        parseCase("e.lit_tru", "tru");
        parseCase("e.lit_nul", "nul");
        parseCase("e.lit_fals", "fals");
        parseCase("e.lit_truex", "truex");
        parseCase("e.lit_nullx", "nullx");
        parseCase("e.lit_falsex", "falsex");
        parseCase("e.lit_nulx", "nulx");
        parseCase("e.lit_falsx", "falsx");
        parseCase("e.str_unterm", "\"abc");
        parseCase("e.str_unterm_esc", "\"a\\");
        parseCase("e.str_bad_esc", "\"a\\q\"");
        parseCase("e.str_esc_x", "\"\\x41\"");
        parseCase("e.str_unicode_incomplete", "\"a\\u12\"");
        parseCase("e.str_unicode_badhex", "\"a\\u12g4\"");
        parseCase("e.str_unpaired_high", "\"a\\ud800\"");
        parseCase("e.str_unpaired_high_x", "\"a\\ud800x\"");
        parseCase("e.str_unpaired_high_u", "\"a\\ud800\\u0041\"");
        parseCase("e.str_invalid_low", "\"a\\ud800\\u0041\"");
        parseCase("e.str_unpaired_low", "\"a\\udc00\"");
        parseCase("e.str_low_incomplete", "\"a\\ud800\\u12\"");
        parseCase("e.str_low_badhex", "\"a\\ud800\\u12g4\"");
        parseCase("e.str_ctrl_nl", "\"a\nb\"");
        parseCase("e.str_ctrl_tab", "\"a\tb\"");
        parseCase("e.str_ctrl_nul", std::string("\"a\0b\"", 5));
        parseCase("e.str_ctrl_01", "\"a\x01z\"");
        parseCase("e.num_minus", "-");
        parseCase("e.num_minus_a", "-a");
        parseCase("e.num_plus", "+1");
        parseCase("e.num_dot", ".5");
        parseCase("e.num_leading0", "01");
        parseCase("e.num_leading0_neg", "-01");
        parseCase("e.num_leading0_arr", "[01]");
        parseCase("e.num_leading0_obj", "{\"a\":01}");
        parseCase("e.num_frac_empty", "1.");
        parseCase("e.num_frac_dot_e", "1.e2");
        parseCase("e.num_frac_neg", "-1.");
        parseCase("e.num_exp_empty", "1e");
        parseCase("e.num_exp_plus", "1e+");
        parseCase("e.num_exp_minus", "1e-");
        parseCase("e.num_exp_bad", "1e+x");
        parseCase("e.num_overflow", "1e309");
        parseCase("e.num_overflow_neg", "-1e309");
        parseCase("e.num_overflow_int", "1e999");
        parseCase("e.trailing_sp", "1 x");
        parseCase("e.trailing_comma_top", "1,2");
        parseCase("e.arr_trailing_comma", "[1,]");
        parseCase("e.arr_missing_comma", "[1 2]");
        parseCase("e.arr_unterminated", "[1,2");
        parseCase("e.arr_unterminated2", "[1,");
        parseCase("e.arr_rbracket_after_value", "[1 2]");
        parseCase("e.obj_trailing_comma", "{\"a\":1,}");
        parseCase("e.obj_missing_comma", "{\"a\":1 \"b\":2}");
        parseCase("e.obj_missing_colon", "{\"a\" 1}");
        parseCase("e.obj_nonstring_key", "{1:2}");
        parseCase("e.obj_missing_value", "{\"a\":}");
        parseCase("e.obj_unterminated", "{\"a\":1");
        parseCase("e.obj_unterminated_key", "{\"a\"");
        parseCase("e.obj_mismatch_close", "{\"a\":1]");
        parseCase("e.obj_extra_close", "{\"a\":1}}");
        parseCase("e.obj_key_after_comma", "{\"a\":1,}");
        parseCase("e.obj_value_eof", "{\"a\":");
        parseCase("e.obj_key_eof", "{\"a\":1,\"b\"");
        parseCase("e.obj_key_colon_eof", "{\"a\":1,\"b\":");
        parseCase("e.obj_unterminated_nested", "{\"a\":[1,2}");
        parseCase("e.arr_unterminated_nested", "[{\"a\":1]");
        parseCase("e.unexpected_x", "x");
        parseCase("e.unexpected_tilde", "~");
        parseCase("e.unexpected_hash", "#");
        parseCase("e.unexpected_01byte", std::string("\x01", 1));
        parseCase("e.unexpected_nul", std::string(1, '\0'));
        parseCase("e.unexpected_ff", std::string("\xff", 1));
        parseCase("e.unexpected_0x7f", std::string("\x7f", 1));
        parseCase("e.unexpected_after_lbrace", "{\x01:1}");
        parseCase("e.unexpected_after_ws", "   ?");
        // Note: "1 x" above also checks trailing characters at the post-number
        // position; these check trailing characters directly after a value.
        parseCase("e.trailing_after_obj", "{\"a\":1} x");
        parseCase("e.trailing_after_arr", "[1,2] [3]");
        parseCase("e.trailing_after_str", "\"a\"\"b\"");
        parseCase("e.trailing_after_lit", "truefalse");
        parseCase("e.unexpected_in_arr", "[x]");
        parseCase("e.unexpected_after_comma", "[1,x]");
        parseCase("e.unexpected_obj_val", "{\"a\":x}");
        parseCase("e.unexpected_utf8", std::string("\xc3\xa9", 2));
        parseCase("e.obj_key_unterm", "{\"");
        parseCase("e.bad_escape_key", "{\"a\\q\":1}");
        parseCase("e.ctrl_key", "{\"a\nb\":1}");
        parseCase("e.key_unpaired_high", "{\"\\ud800\":1}");
        parseCase("e.arr_invalid_exp", "[1e]");
        parseCase("e.arr_leading_zero", "[-01]");
        parseCase("e.arr_trailing_comma_ws", "[1 , ]");
        parseCase("e.obj_trailing_comma_ws", "{\"a\":1 , }");
        parseCase("e.str_u_eof", "\"\\u\"");
        parseCase("e.str_high_then_n", "\"\\ud800\\n\"");
        parseCase("e.str_high_then_backslash", "\"\\ud800\\\\\"");
        parseCase("e.str_surrogate_then_low", "\"\\ud83d\\ude00\\udc00\"");
        parseCase("e.str_raw_nul", std::string("\"a\0b\"", 5));
        parseCase("e.nul_after_number", std::string("1\0", 2));
        parseCase("e.lit_in_arr", "[tru]");
        parseCase("e.lit_truex_in_arr", "[truex]");
        parseCase("e.lit_falsex_in_obj", "{\"a\":falsx}");

        // --- deep nesting ---
        {
            std::string ok512 = std::string(512, '[') + "0" + std::string(512, ']');
            parseCase("deep.arr512", ok512);
            std::string bad513 = std::string(513, '[') + "0" + std::string(513, ']');
            parseCase("deep.arr513", bad513);
            std::string ws513 = std::string(513, '[') + "   0" + std::string(513, ']');
            parseCase("deep.arr513_ws", ws513);
            std::string nestedObj = "";
            for (int i = 0; i < 100; ++i) nestedObj += "{\"a\":";
            nestedObj += "0";
            for (int i = 0; i < 100; ++i) nestedObj += "}";
            parseCase("deep.obj100", nestedObj);
            std::string objBad513 = "";
            for (int i = 0; i < 513; ++i) objBad513 += "{\"a\":";
            objBad513 += "0";
            for (int i = 0; i < 513; ++i) objBad513 += "}";
            parseCase("deep.obj513", objBad513);
            std::string objWs513 = "";
            for (int i = 0; i < 513; ++i) objWs513 += "{\"a\":";
            objWs513 += "   0";
            for (int i = 0; i < 513; ++i) objWs513 += "}";
            parseCase("deep.obj513_ws", objWs513);
            std::string mixed;
            for (int i = 0; i < 256; ++i) mixed += '[';
            for (int i = 0; i < 256; ++i) mixed += "{\"k\":";
            mixed += "1";
            for (int i = 0; i < 256; ++i) mixed += '}';
            for (int i = 0; i < 256; ++i) mixed += ']';
            parseCase("deep.mixed512", mixed);
        }
    }

    void sectionPretty() {
        prettyCase("pr.empty_arr", "[]");
        prettyCase("pr.empty_obj", "{}");
        prettyCase("pr.arr_empty_nested", "[[]]");
        prettyCase("pr.arr", "[1,2,3]");
        prettyCase("pr.arr_mixed", "[1,[2,[3]]]");
        prettyCase("pr.obj", "{\"a\":[1,2],\"b\":{}}");
        prettyCase("pr.obj_nested", "{\"z\":1,\"a\":{\"y\":[true,null]}}");
        prettyCase("pr.obj_str_escape", "{\"k\\\"q\":\"v\\\\n\",\"a\":\"x\"}");
        prettyCase("pr.builtins",
                   "{\"name\": \"hydrogen\", \"version\": 1, \"tags\": [\"fast\", "
                   "\"light\"], \"ok\": true, \"nothing\": null, \"pi\": 3.5}");
        prettyCase("pr.scalar_obj", "{\"a\":1}");
        prettyCase("pr.scalar_arr", "[0]");
        prettyCase("pr.deep3", "[[[1]]]");
        prettyCase("pr.deep20", std::string(20, '[') + "1" + std::string(20, ']'));
        prettyCase("pr.obj_utf8_keys",
                   "{\"\xc3\xa9\":1,\"z\":2,\"A\":3,\"\":4,\"a\":5}");
        prettyCase("pr.obj_escapes",
                   "{\"a\":\"\\n\\t\\u0001\",\"b\":\"\\u0000\"}");
        prettyCase("pr.empty_mixed", "{\"a\":[],\"b\":{}}");
        prettyCase("pr.arr_empty_objs", "[{},[]]");
        prettyCase("pr.scalar_null", "null");
        prettyCase("pr.scalar_num", "42");
        prettyCase("pr.scalar_str", "\"x\"");
        {
            std::string many = "{";
            for (int i = 0; i < 20; ++i) {
                if (i) many += ',';
                char buf[64];
                std::snprintf(buf, sizeof(buf), "\"key%02d\":%d", 19 - i, i);
                many += buf;
            }
            many += "}";
            prettyCase("pr.obj_many", many);
        }
    }

    void sectionEq() {
        eqCase("eq.obj_order", "{\"a\":1,\"b\":[true,null]}",
               "{\"b\":[true,null],\"a\":1}");
        eqCase("eq.obj_diff_val", "{\"a\":1}", "{\"a\":2}");
        eqCase("eq.obj_extra", "{\"a\":1}", "{\"a\":1,\"b\":2}");
        eqCase("eq.obj_empty", "{}", "{}");
        eqCase("eq.obj_vs_arr", "{}", "[]");
        eqCase("eq.int_float", "1", "1.0");
        eqCase("eq.float_int", "1.0", "1");
        eqCase("eq.int_same", "-42", "-42");
        eqCase("eq.int_diff", "-42", "42");
        eqCase("eq.bool_true", "true", "true");
        eqCase("eq.bool_false", "false", "false");
        eqCase("eq.bool_diff", "true", "false");
        eqCase("eq.bool_vs_int", "true", "1");
        eqCase("eq.null_null", "null", "null");
        eqCase("eq.null_vs_false", "null", "false");
        eqCase("eq.str_same", "\"h\\u00e9\"", "\"h\xc3\xa9\"");
        eqCase("eq.str_diff", "\"abc\"", "\"abd\"");
        eqCase("eq.str_nul", "\"a\\u0000b\"", "\"a\\u0000b\"");
        eqCase("eq.arr_nested", "[1,[2,{\"x\":3}]]", "[1,[2,{\"x\":3}]]");
        eqCase("eq.arr_nested_reorder", "[{\"a\":1,\"b\":2}]",
               "[{\"b\":2,\"a\":1}]");
        eqCase("eq.arr_diff", "[1,2,3]", "[1,2,4]");
        eqCase("eq.arr_len", "[1,2]", "[1,2,3]");
        eqCase("eq.arr_order", "[1,2]", "[2,1]");
        eqCase("eq.float_eq", "3.5", "3.5000000000000000");
        eqCase("eq.float_zero", "-0.0", "0.0");
        eqCase("eq.float_1e20", "1e20", "100000000000000000000.0");
        eqCase("eq.float_diff", "3.5", "3.25");
        eqCase("eq.big_obj",
               "{\"k1\":[1,2,{\"z\":null,\"a\":true}],\"k2\":{\"m\":\"s\"}}",
               "{\"k2\":{\"m\":\"s\"},\"k1\":[1,2,{\"a\":true,\"z\":null}]}");
        eqCase("eq.empty_str_vs_empty_arr", "\"\"", "[]");
        eqCase("eq.int_neg0_zero", "-0", "0");
        eqCase("eq.intneg0_vs_float", "-0", "-0.0");
        eqCase("eq.float_neg0_neg0", "-0.0", "-0.0");
        eqCase("eq.float_neg0_zero", "-0.0", "0.0");
        eqCase("eq.str_esc_equiv", "\"a\\u0062c\"", "\"abc\"");
        eqCase("eq.obj_utf8_keys_reorder", "{\"\xc3\xa9\":1,\"a\":2}",
               "{\"a\":2,\"\xc3\xa9\":1}");
        eqCase("eq.obj_dup_keys", "{\"a\":1,\"a\":2}", "{\"a\":2}");
        eqCase("eq.obj_nul_key", "{\"a\\u0000b\":1}", "{\"a\\u0000b\":1}");
        eqCase("eq.obj_nul_key_diff", "{\"a\\u0000b\":1}",
               "{\"a\\u0000c\":1}");
        eqCase("eq.arr_many", "[1,2,3,4,5,6,7,8]", "[1,2,3,4,5,6,7,8]");
        eqCase("eq.floats_exponent", "1e20", "1e+20");

        // Constructed nodes: NaN, infinities, and pointer-identity traps.
        auto setFloat = [&](const std::string& g, uint64_t bits) {
            a.movImm(X0, bits);
            a.bl("h_rt_json_float");
            store(g, X0);
        };
        auto setInt = [&](const std::string& g, int64_t v) {
            a.movImm(X0, static_cast<uint64_t>(v));
            a.bl("h_rt_json_int");
            store(g, X0);
        };
        // Same NaN node compared with itself must still be false (no pointer
        // shortcut): NaN != NaN.
        setFloat("g_node", 0x7FF8000000000000ULL);
        eqNodesCase("eq.nan_self_same_node", "g_node", "g_node", false);
        // Two distinct qNaN nodes.
        setFloat("g_node", 0x7FF8000000000000ULL);
        setFloat("g_node2", 0x7FF8000000000000ULL);
        eqNodesCase("eq.nan_nan", "g_node", "g_node2", false);
        // sNaN vs qNaN.
        setFloat("g_node", 0x7FF0000000000001ULL);
        setFloat("g_node2", 0x7FF8000000000000ULL);
        eqNodesCase("eq.snan_qnan", "g_node", "g_node2", false);
        // +inf == +inf; +inf != -inf.
        setFloat("g_node", 0x7FF0000000000000ULL);
        setFloat("g_node2", 0x7FF0000000000000ULL);
        eqNodesCase("eq.inf_inf", "g_node", "g_node2", true);
        setFloat("g_node", 0x7FF0000000000000ULL);
        setFloat("g_node2", 0xFFF0000000000000ULL);
        eqNodesCase("eq.inf_ninf", "g_node", "g_node2", false);
        // +0.0 == -0.0.
        setFloat("g_node", dbits(0.0));
        setFloat("g_node2", dbits(-0.0));
        eqNodesCase("eq.f0_fm0", "g_node", "g_node2", true);
        // Same int node compared with itself: true.
        setInt("g_node", 7);
        eqNodesCase("eq.int_self", "g_node", "g_node", true);
        // Int 7 != Float 7.0 (tag strictness).
        setInt("g_node", 7);
        setFloat("g_node2", dbits(7.0));
        eqNodesCase("eq.int_vs_float", "g_node", "g_node2", false);
        // Distinct but equal arrays/objects.
        parseToNode("[7,{\"a\":1}]", "g_node");
        parseToNode("[7,{\"a\":1}]", "g_node2");
        eqNodesCase("eq.arr_distinct_nested", "g_node", "g_node2", true);
        // Same empty array node with itself.
        parseToNode("[]", "g_node");
        eqNodesCase("eq.arr_self", "g_node", "g_node", true);
        // NaN node stored in an array: array equality must propagate false.
        setFloat("g_node", 0x7FF8000000000000ULL);
        a.movz(X0, 0);
        a.bl("h_rt_arr_new");
        store("g_arr", X0);
        load(X0, "g_arr");
        load(X1, "g_node");
        a.bl("h_rt_arr_push");
        store("g_arr", X0);
        load(X0, "g_arr");
        a.bl("h_rt_json_array");
        store("g_node", X0);
        a.movz(X0, 0);
        a.bl("h_rt_arr_new");
        store("g_arr", X0);
        setFloat("g_node2", 0x7FF8000000000000ULL);
        load(X0, "g_arr");
        load(X1, "g_node2");
        a.bl("h_rt_arr_push");
        store("g_arr", X0);
        load(X0, "g_arr");
        a.bl("h_rt_json_array");
        store("g_node2", X0);
        eqNodesCase("eq.arr_with_nan", "g_node", "g_node2", false);
    }

    void sectionPredicates() {
        parseToNode("null", "g_node");
        isMaskCase("is.null", "g_node", 0);
        parseToNode("true", "g_node");
        isMaskCase("is.bool", "g_node", 1);
        parseToNode("42", "g_node");
        isMaskCase("is.int", "g_node", 2);
        parseToNode("3.5", "g_node");
        isMaskCase("is.float", "g_node", 3);
        parseToNode("\"s\"", "g_node");
        isMaskCase("is.string", "g_node", 4);
        parseToNode("[1,2]", "g_node");
        isMaskCase("is.array", "g_node", 5);
        parseToNode("{\"a\":1}", "g_node");
        isMaskCase("is.object", "g_node", 6);
        // Constructed nodes for all tags as well.
        nullCase("isprep.null");
        // g_node was overwritten by nullCase; re-run masks for constructed nodes.
        isMaskCase("is.null_ctor", "g_node", 0);
        boolCase("isprep.bool", 1);
        isMaskCase("is.bool_ctor", "g_node", 1);
        intCase("isprep.int", 5);
        isMaskCase("is.int_ctor", "g_node", 2);
        floatCase("isprep.float", dbits(2.5));
        isMaskCase("is.float_ctor", "g_node", 3);
        stringCase("isprep.str", "s");
        isMaskCase("is.string_ctor", "g_node", 4);
    }

    void sectionAccessors() {
        // ---- as_bool ----
        parseToNode("true", "g_node");
        asBitsCase("asbool.true", "g_node", "h_rt_json_as_bool", 1);
        parseToNode("false", "g_node");
        asBitsCase("asbool.false", "g_node", "h_rt_json_as_bool", 0);
        boolCase("asbool.prep_bool7", 7);
        asBitsCase("asbool.normalized", "g_node", "h_rt_json_as_bool", 1);
        parseToNode("1", "g_node");
        asNoneCase("asbool.int", "g_node", "h_rt_json_as_bool");
        parseToNode("null", "g_node");
        asNoneCase("asbool.null", "g_node", "h_rt_json_as_bool");
        parseToNode("\"true\"", "g_node");
        asNoneCase("asbool.str", "g_node", "h_rt_json_as_bool");
        parseToNode("[true]", "g_node");
        asNoneCase("asbool.arr", "g_node", "h_rt_json_as_bool");

        // ---- as_int ----
        parseToNode("-42", "g_node");
        asBitsCase("asint.neg", "g_node", "h_rt_json_as_int", static_cast<uint64_t>(-42LL));
        parseToNode("9223372036854775807", "g_node");
        asBitsCase("asint.max", "g_node", "h_rt_json_as_int",
                   static_cast<uint64_t>(INT64_MAX));
        parseToNode("-9223372036854775808", "g_node");
        asBitsCase("asint.min", "g_node", "h_rt_json_as_int",
                   static_cast<uint64_t>(INT64_MIN));
        parseToNode("0", "g_node");
        asBitsCase("asint.zero", "g_node", "h_rt_json_as_int", 0);
        parseToNode("1.0", "g_node");
        asNoneCase("asint.float", "g_node", "h_rt_json_as_int");
        parseToNode("true", "g_node");
        asNoneCase("asint.bool", "g_node", "h_rt_json_as_int");
        parseToNode("\"1\"", "g_node");
        asNoneCase("asint.str", "g_node", "h_rt_json_as_int");
        parseToNode("null", "g_node");
        asNoneCase("asint.null", "g_node", "h_rt_json_as_int");
        parseToNode("[1]", "g_node");
        asNoneCase("asint.arr", "g_node", "h_rt_json_as_int");
        parseToNode("{\"a\":1}", "g_node");
        asNoneCase("asint.obj", "g_node", "h_rt_json_as_int");

        // ---- as_float (Float or Int) ----
        floatCase("asfloat.prep_3_5", dbits(3.5));
        asBitsCase("asfloat.float", "g_node", "h_rt_json_as_float", dbits(3.5));
        floatCase("asfloat.prep_neg0", dbits(-0.0));
        asBitsCase("asfloat.neg0", "g_node", "h_rt_json_as_float", dbits(-0.0));
        floatCase("asfloat.prep_inf", 0x7FF0000000000000ULL);
        asBitsCase("asfloat.inf", "g_node", "h_rt_json_as_float",
                   0x7FF0000000000000ULL);
        intCase("asfloat.prep_int3", 3);
        asBitsCase("asfloat.from_int", "g_node", "h_rt_json_as_float", dbits(3.0));
        intCase("asfloat.prep_intneg2", -2);
        asBitsCase("asfloat.from_int_neg", "g_node", "h_rt_json_as_float",
                   dbits(-2.0));
        intCase("asfloat.prep_int0", 0);
        asBitsCase("asfloat.from_int0", "g_node", "h_rt_json_as_float", dbits(0.0));
        intCase("asfloat.prep_int_min", INT64_MIN);
        asBitsCase("asfloat.from_int_min", "g_node", "h_rt_json_as_float",
                   dbits(static_cast<double>(INT64_MIN)));
        intCase("asfloat.prep_int_2p53p1", 9007199254740993LL);
        asBitsCase("asfloat.from_int_2p53p1", "g_node", "h_rt_json_as_float",
                   dbits(static_cast<double>(9007199254740993LL)));
        parseToNode("42", "g_node");
        asBitsCase("asfloat.from_parsed_int", "g_node", "h_rt_json_as_float",
                   dbits(42.0));
        parseToNode("null", "g_node");
        asNoneCase("asfloat.null", "g_node", "h_rt_json_as_float");
        parseToNode("true", "g_node");
        asNoneCase("asfloat.bool", "g_node", "h_rt_json_as_float");
        parseToNode("\"3.5\"", "g_node");
        asNoneCase("asfloat.str", "g_node", "h_rt_json_as_float");
        parseToNode("[3.5]", "g_node");
        asNoneCase("asfloat.arr", "g_node", "h_rt_json_as_float");
        parseToNode("{\"a\":3.5}", "g_node");
        asNoneCase("asfloat.obj", "g_node", "h_rt_json_as_float");

        // ---- as_string ----
        parseToNode("\"h\\u00e9 \\ud83d\\ude00\"", "g_node");
        asStrCase("asstr.unicode", "g_node", "h_rt_json_as_string",
                  "h\xc3\xa9 \xf0\x9f\x98\x80");
        parseToNode("\"\"", "g_node");
        asStrCase("asstr.empty", "g_node", "h_rt_json_as_string", "");
        parseToNode("\"a\\u0000b\"", "g_node");
        asStrCase("asstr.nul", "g_node", "h_rt_json_as_string",
                  std::string("a\0b", 3));
        intCase("asstr.prep_int", 1);
        asNoneCase("asstr.int", "g_node", "h_rt_json_as_string");
        parseToNode("null", "g_node");
        asNoneCase("asstr.null", "g_node", "h_rt_json_as_string");
        parseToNode("true", "g_node");
        asNoneCase("asstr.bool", "g_node", "h_rt_json_as_string");
        parseToNode("[1]", "g_node");
        asNoneCase("asstr.arr", "g_node", "h_rt_json_as_string");
        intCase("asfloat.prep_int_max", INT64_MAX);
        asBitsCase("asfloat.from_int_max", "g_node", "h_rt_json_as_float",
                   dbits(static_cast<double>(INT64_MAX)));
        parseToNode("9223372036854775807", "g_node");
        asBitsCase("asfloat.from_parsed_int_max", "g_node", "h_rt_json_as_float",
                   dbits(static_cast<double>(INT64_MAX)));
        intCase("asint.prep_ctor", 123);
        asBitsCase("asint.ctor", "g_node", "h_rt_json_as_int", 123);
        boolCase("asbool.prep_ctor", 1);
        asBitsCase("asbool.ctor", "g_node", "h_rt_json_as_bool", 1);
        stringCase("asstr.prep_ctor", "hi");
        asStrCase("asstr.ctor", "g_node", "h_rt_json_as_string", "hi");
    }

    void sectionGetAtLen() {
        // ---- get ----
        parseToNode("{\"a\":1,\"b\":\"x\",\"c\":[true,null],\"d\":3.5}", "g_node");
        getSomeCase("get.a", "g_node", "a", "1");
        getSomeCase("get.b", "g_node", "b", "\"x\"");
        getSomeCase("get.c", "g_node", "c", "[true,null]");
        getSomeCase("get.d", "g_node", "d", "3.5");
        getSomeCase("get.empty_key_obj", "g_node", "a", "1");  // sanity
        getNoneCase("get.missing", "g_node", "zz");
        getNoneCase("get.missing_empty", "g_node", "");
        parseToNode("{\"\":7}", "g_node");
        getSomeCase("get.emptykey", "g_node", "", "7");
        parseToNode("{\"a\":1,\"a\":2}", "g_node");
        getSomeCase("get.dup_last", "g_node", "a", "2");
        lenCase("get.dup_len", "g_node", 1);
        // get on non-objects
        parseToNode("[1,2]", "g_node");
        getNoneCase("get.on_arr", "g_node", "a");
        parseToNode("\"a\"", "g_node");
        getNoneCase("get.on_str", "g_node", "a");
        parseToNode("null", "g_node");
        getNoneCase("get.on_null", "g_node", "a");
        parseToNode("42", "g_node");
        getNoneCase("get.on_int", "g_node", "a");

        // ---- at ----
        parseToNode("[10,20,30]", "g_node");
        atSomeCase("at.0", "g_node", 0, "10");
        atSomeCase("at.1", "g_node", 1, "20");
        atSomeCase("at.2", "g_node", 2, "30");
        atNoneCase("at.len", "g_node", 3);
        atNoneCase("at.neg1", "g_node", -1);
        atNoneCase("at.min", "g_node", INT64_MIN);
        atNoneCase("at.max", "g_node", INT64_MAX);
        parseToNode("[\"x\",[1],{\"k\":null}]", "g_node");
        atSomeCase("at.str", "g_node", 0, "\"x\"");
        atSomeCase("at.arr", "g_node", 1, "[1]");
        atSomeCase("at.obj", "g_node", 2, "{\"k\":null}");
        parseToNode("[]", "g_node");
        atNoneCase("at.empty", "g_node", 0);
        // at on non-arrays
        parseToNode("{\"0\":\"a\"}", "g_node");
        atNoneCase("at.on_obj", "g_node", 0);
        parseToNode("\"abc\"", "g_node");
        atNoneCase("at.on_str", "g_node", 0);
        parseToNode("null", "g_node");
        atNoneCase("at.on_null", "g_node", 0);
        parseToNode("{\"a\":false,\"b\":null,\"c\":0,\"d\":\"\",\"e\":[]}",
                    "g_node");
        getSomeCase("get.false", "g_node", "a", "false");
        getSomeCase("get.null", "g_node", "b", "null");
        getSomeCase("get.zero", "g_node", "c", "0");
        getSomeCase("get.emptystr", "g_node", "d", "\"\"");
        getSomeCase("get.emptyarr", "g_node", "e", "[]");
        // Keys with embedded NUL bytes: full-length match only.
        parseToNode("{\"a\\u0000b\":1}", "g_node");
        getSomeCase("get.nul_key", "g_node", std::string("a\0b", 3), "1");
        getNoneCase("get.nul_key_prefix", "g_node", "a");
        getNoneCase("get.nul_key_diff", "g_node", std::string("a\0c", 3));
        getNoneCase("get.nul_key_suffix", "g_node", std::string("a\0bc", 4));

        // ---- len ----
        parseToNode("\"h\\u00e9\"", "g_node");
        lenCase("len.str_utf8", "g_node", 3);
        parseToNode("\"\"", "g_node");
        lenCase("len.str_empty", "g_node", 0);
        parseToNode("\"a\\u0000b\"", "g_node");
        lenCase("len.str_nul", "g_node", 3);
        parseToNode("[1,2,3]", "g_node");
        lenCase("len.arr", "g_node", 3);
        parseToNode("[]", "g_node");
        lenCase("len.arr_empty", "g_node", 0);
        parseToNode("{\"a\":1,\"b\":2}", "g_node");
        lenCase("len.obj", "g_node", 2);
        parseToNode("{}", "g_node");
        lenCase("len.obj_empty", "g_node", 0);
        parseToNode("null", "g_node");
        lenCase("len.null", "g_node", 0);
        parseToNode("true", "g_node");
        lenCase("len.bool", "g_node", 0);
        parseToNode("42", "g_node");
        lenCase("len.int", "g_node", 0);
        parseToNode("3.5", "g_node");
        lenCase("len.float", "g_node", 0);
        std::string abcLbl = a.addString("ab\xc3\xa9");
        loadStr(X0, abcLbl);
        a.bl("h_rt_json_string");
        store("g_node", X0);
        lenCase("len.ctor_str", "g_node", 4);

        // ---- get/at on constructed (non-parse) nodes ----
        // map {"z": json_int(9)} -> json_object
        a.movz(X0, 0);
        a.bl("h_rt_map_new");
        store("g_map", X0);
        a.movz(X0, 9);
        a.bl("h_rt_json_int");
        store("g_val", X0);
        std::string zl = a.addString("z");
        load(X0, "g_map");
        loadStr(X1, zl);
        load(X2, "g_val");
        a.movAbs(X3, "h_rt_str_eq");
        a.bl("h_rt_map_set");
        load(X0, "g_map");
        a.bl("h_rt_json_object");
        store("g_node", X0);
        getSomeCase("get.ctor_obj", "g_node", "z", "9");
        getNoneCase("get.ctor_obj_missing", "g_node", "a");
        // arr [json_bool(1), json_null()] -> json_array
        a.movz(X0, 0);
        a.bl("h_rt_arr_new");
        store("g_arr", X0);
        a.movz(X0, 1);
        a.bl("h_rt_json_bool");
        store("g_val", X0);
        load(X0, "g_arr");
        load(X1, "g_val");
        a.bl("h_rt_arr_push");
        store("g_arr", X0);
        a.bl("h_rt_json_null");
        store("g_val", X0);
        load(X0, "g_arr");
        load(X1, "g_val");
        a.bl("h_rt_arr_push");
        store("g_arr", X0);
        load(X0, "g_arr");
        a.bl("h_rt_json_array");
        store("g_node", X0);
        atSomeCase("at.ctor_arr0", "g_node", 0, "true");
        atSomeCase("at.ctor_arr1", "g_node", 1, "null");
        atNoneCase("at.ctor_arr2", "g_node", 2);
        lenCase("len.ctor_arr", "g_node", 2);
    }

    void sectionCloning() {
        std::string lblA = a.addString("a");
        std::string lblB = a.addString("b");
        std::string lblC = a.addString("c");
        std::string lblZZ = a.addString("zz");

        // ---- json_array copies the input array ----
        a.movz(X0, 0);
        a.bl("h_rt_arr_new");
        store("g_arr", X0);
        a.movz(X0, 7);
        a.bl("h_rt_json_int");
        store("g_val", X0);
        load(X0, "g_arr");
        load(X1, "g_val");
        a.bl("h_rt_arr_push");
        store("g_arr", X0);
        load(X0, "g_arr");
        a.bl("h_rt_json_array");
        store("g_node", X0);
        stringifyNode("clone.arr_before", "g_node", "[7]");
        // Shallow copy: node.at(0) payload pointer equals arr[0].
        load(X10, "g_arr");
        a.ldr(X11, X10, 16);
        store("g_tmp", X11);
        load(X0, "g_node");
        a.movz(X1, 0);
        a.bl("h_rt_json_at");
        a.ldr(X0, X0, 8);
        load(X12, "g_tmp");
        a.cmp(X0, X12);
        a.cset(X0, EQ);
        store("g_tmp", X0);
        printLit("clone.arr_shallow=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_bool");
        printLit("\n");
        expected += "clone.arr_shallow=true\n";
        // Mutate the source array after node construction.
        a.movz(X0, 8);
        a.bl("h_rt_json_int");
        store("g_val", X0);
        load(X0, "g_arr");
        load(X1, "g_val");
        a.bl("h_rt_arr_push");
        store("g_arr", X0);
        load(X10, "g_arr");
        a.ldr(X0, X10, 0);
        store("g_tmp", X0);
        printLit("clone.arr_src_len=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += "clone.arr_src_len=2\n";
        lenCase("clone.arr_node_len", "g_node", 1);
        stringifyNode("clone.arr_after", "g_node", "[7]");

        // ---- json_object copies the input map ----
        a.movz(X0, 0);
        a.bl("h_rt_map_new");
        store("g_map", X0);
        a.movz(X0, 1);
        a.bl("h_rt_json_int");
        store("g_val", X0);
        load(X0, "g_map");
        loadStr(X1, lblA);
        load(X2, "g_val");
        a.movAbs(X3, "h_rt_str_eq");
        a.bl("h_rt_map_set");
        // Capture value pointer stored in source map for shallow check.
        load(X0, "g_map");
        loadStr(X1, lblA);
        a.movAbs(X2, "h_rt_str_eq");
        a.bl("h_rt_map_get");
        store("g_tmp", X0);
        load(X0, "g_map");
        a.bl("h_rt_json_object");
        store("g_node", X0);
        stringifyNode("clone.obj_before", "g_node", "{\"a\":1}");
        load(X0, "g_node");
        loadStr(X1, lblA);
        a.bl("h_rt_json_get");
        a.ldr(X0, X0, 8);
        load(X12, "g_tmp");
        a.cmp(X0, X12);
        a.cset(X0, EQ);
        store("g_tmp", X0);
        printLit("clone.obj_shallow=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_bool");
        printLit("\n");
        expected += "clone.obj_shallow=true\n";
        // Add a new key to the source map.
        a.movz(X0, 2);
        a.bl("h_rt_json_int");
        store("g_val", X0);
        load(X0, "g_map");
        loadStr(X1, lblB);
        load(X2, "g_val");
        a.movAbs(X3, "h_rt_str_eq");
        a.bl("h_rt_map_set");
        load(X10, "g_map");
        a.ldr(X0, X10, 0);
        store("g_tmp", X0);
        printLit("clone.obj_src_len=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += "clone.obj_src_len=2\n";
        lenCase("clone.obj_node_len", "g_node", 1);
        getNoneCase("clone.obj_get_newkey", "g_node", "b");
        stringifyNode("clone.obj_after_add", "g_node", "{\"a\":1}");
        // Overwrite an existing key in the source map.
        a.movz(X0, 9);
        a.bl("h_rt_json_int");
        store("g_val", X0);
        load(X0, "g_map");
        loadStr(X1, lblA);
        load(X2, "g_val");
        a.movAbs(X3, "h_rt_str_eq");
        a.bl("h_rt_map_set");
        getSomeCase("clone.obj_get_after_replace", "g_node", "a", "1");
        lenCase("clone.obj_len_after_replace", "g_node", 1);

        // ---- as_array returns a copy ----
        parseToNode("[1,\"x\",null,[true]]", "g_node");
        load(X0, "g_node");
        a.bl("h_rt_json_as_array");
        store("g_opt", X0);
        checkOptTagCase("clone.asarr_opt_tag", "g_opt", 0);
        load(X10, "g_opt");
        a.ldr(X0, X10, 8);
        store("g_arr", X0);
        load(X10, "g_arr");
        a.ldr(X0, X10, 0);
        store("g_tmp", X0);
        printLit("clone.asarr_len=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += "clone.asarr_len=4\n";
        arrElemCase("clone.asarr_e0", "g_arr", 0, "1");
        arrElemCase("clone.asarr_e1", "g_arr", 1, "\"x\"");
        arrElemCase("clone.asarr_e2", "g_arr", 2, "null");
        arrElemCase("clone.asarr_e3", "g_arr", 3, "[true]");
        // Push into the returned copy; the node must stay unchanged.
        a.movz(X0, 9);
        a.bl("h_rt_json_int");
        store("g_val", X0);
        load(X0, "g_arr");
        load(X1, "g_val");
        a.bl("h_rt_arr_push");
        store("g_arr", X0);
        load(X10, "g_arr");
        a.ldr(X0, X10, 0);
        store("g_tmp", X0);
        printLit("clone.asarr_copy_len_after_push=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += "clone.asarr_copy_len_after_push=5\n";
        lenCase("clone.asarr_node_len", "g_node", 4);
        atNoneCase("clone.asarr_node_at4", "g_node", 4);
        stringifyNode("clone.asarr_node_after", "g_node",
                      "[1,\"x\",null,[true]]");
        // as_array None on other kinds.
        parseToNode("{\"a\":1}", "g_node");
        asNoneCase("asarray.none_obj", "g_node", "h_rt_json_as_array");
        parseToNode("null", "g_node");
        asNoneCase("asarray.none_null", "g_node", "h_rt_json_as_array");
        parseToNode("\"s\"", "g_node");
        asNoneCase("asarray.none_str", "g_node", "h_rt_json_as_array");

        // ---- as_object returns a copy ----
        parseToNode("{\"a\":1,\"b\":[2]}", "g_node");
        load(X0, "g_node");
        a.bl("h_rt_json_as_object");
        store("g_opt", X0);
        checkOptTagCase("clone.asobj_opt_tag", "g_opt", 0);
        load(X10, "g_opt");
        a.ldr(X0, X10, 8);
        store("g_map", X0);
        load(X10, "g_map");
        a.ldr(X0, X10, 0);
        store("g_tmp", X0);
        printLit("clone.asobj_len=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += "clone.asobj_len=2\n";
        load(X0, "g_map");
        loadStr(X1, lblA);
        a.movAbs(X2, "h_rt_str_eq");
        a.bl("h_rt_map_get");
        store("g_val", X0);
        printLit("clone.asobj_a=");
        load(X0, "g_val");
        a.bl("h_rt_json_stringify");
        a.bl("h_rt_print_str");
        printLit("\n");
        expected += "clone.asobj_a=1\n";
        load(X0, "g_map");
        loadStr(X1, lblB);
        a.movAbs(X2, "h_rt_str_eq");
        a.bl("h_rt_map_get");
        store("g_val", X0);
        printLit("clone.asobj_b=");
        load(X0, "g_val");
        a.bl("h_rt_json_stringify");
        a.bl("h_rt_print_str");
        printLit("\n");
        expected += "clone.asobj_b=[2]\n";
        load(X0, "g_map");
        loadStr(X1, lblZZ);
        a.movAbs(X2, "h_rt_str_eq");
        a.bl("h_rt_map_get");
        store("g_tmp", X1);
        printLit("clone.asobj_missing_found=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_bool");
        printLit("\n");
        expected += "clone.asobj_missing_found=false\n";
        // Insert into the returned map; the node must stay unchanged.
        a.movz(X0, 3);
        a.bl("h_rt_json_int");
        store("g_val", X0);
        load(X0, "g_map");
        loadStr(X1, lblC);
        load(X2, "g_val");
        a.movAbs(X3, "h_rt_str_eq");
        a.bl("h_rt_map_set");
        load(X10, "g_map");
        a.ldr(X0, X10, 0);
        store("g_tmp", X0);
        printLit("clone.asobj_copy_len_after_set=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += "clone.asobj_copy_len_after_set=3\n";
        lenCase("clone.asobj_node_len", "g_node", 2);
        getNoneCase("clone.asobj_node_get_c", "g_node", "c");
        stringifyNode("clone.asobj_node_after", "g_node", "{\"a\":1,\"b\":[2]}");
        // as_object None on other kinds.
        parseToNode("[1]", "g_node");
        asNoneCase("asobject.none_arr", "g_node", "h_rt_json_as_object");
        parseToNode("null", "g_node");
        asNoneCase("asobject.none_null", "g_node", "h_rt_json_as_object");
        parseToNode("42", "g_node");
        asNoneCase("asobject.none_int", "g_node", "h_rt_json_as_object");

        // ---- empty array / object through constructors and as_* ----
        a.movz(X0, 0);
        a.bl("h_rt_arr_new");
        store("g_arr", X0);
        load(X0, "g_arr");
        a.bl("h_rt_json_array");
        store("g_node", X0);
        stringifyNode("clone.arr_empty_ctor", "g_node", "[]");
        a.movz(X0, 0);
        a.bl("h_rt_map_new");
        store("g_map", X0);
        load(X0, "g_map");
        a.bl("h_rt_json_object");
        store("g_node", X0);
        stringifyNode("clone.obj_empty_ctor", "g_node", "{}");

        parseToNode("[]", "g_node");
        load(X0, "g_node");
        a.bl("h_rt_json_as_array");
        store("g_opt", X0);
        checkOptTagCase("clone.asarr_empty_tag", "g_opt", 0);
        load(X10, "g_opt");
        a.ldr(X0, X10, 8);
        store("g_arr", X0);
        load(X10, "g_arr");
        a.ldr(X0, X10, 0);
        store("g_tmp", X0);
        printLit("clone.asarr_empty_len=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += "clone.asarr_empty_len=0\n";
        a.movz(X0, 1);
        a.bl("h_rt_json_int");
        store("g_val", X0);
        load(X0, "g_arr");
        load(X1, "g_val");
        a.bl("h_rt_arr_push");
        store("g_arr", X0);
        load(X10, "g_arr");
        a.ldr(X0, X10, 0);
        store("g_tmp", X0);
        printLit("clone.asarr_empty_copy_len=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += "clone.asarr_empty_copy_len=1\n";
        lenCase("clone.asarr_empty_node_len", "g_node", 0);

        parseToNode("{}", "g_node");
        load(X0, "g_node");
        a.bl("h_rt_json_as_object");
        store("g_opt", X0);
        checkOptTagCase("clone.asobj_empty_tag", "g_opt", 0);
        load(X10, "g_opt");
        a.ldr(X0, X10, 8);
        store("g_map", X0);
        load(X10, "g_map");
        a.ldr(X0, X10, 0);
        store("g_tmp", X0);
        printLit("clone.asobj_empty_len=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += "clone.asobj_empty_len=0\n";
        std::string lblE = a.addString("e");
        a.movz(X0, 5);
        a.bl("h_rt_json_int");
        store("g_val", X0);
        load(X0, "g_map");
        loadStr(X1, lblE);
        load(X2, "g_val");
        a.movAbs(X3, "h_rt_str_eq");
        a.bl("h_rt_map_set");
        load(X10, "g_map");
        a.ldr(X0, X10, 0);
        store("g_tmp", X0);
        printLit("clone.asobj_empty_copy_len=");
        load(X0, "g_tmp");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += "clone.asobj_empty_copy_len=1\n";
        lenCase("clone.asobj_empty_node_len", "g_node", 0);
    }

    void sectionAliases() {
        // h_rt_json_to_string / h_rt_json_to_pretty must be synonyms.
        parseToNode("{\"b\":[1,2],\"a\":null}", "g_node");
        printLit("alias.to_string=");
        load(X0, "g_node");
        a.bl("h_rt_json_to_string");
        a.bl("h_rt_print_str");
        printLit("\n");
        expected += "alias.to_string={\"a\":null,\"b\":[1,2]}\n";
        printLit("alias.to_pretty<<<\n");
        load(X0, "g_node");
        a.bl("h_rt_json_to_pretty");
        a.bl("h_rt_print_str");
        printLit("\n>>>\n");
        expected += "alias.to_pretty<<<\n{\n  \"a\": null,\n  \"b\": [\n    1,\n    2\n  ]\n}\n>>>\n";
    }

    void sectionKnownLimits() {
        // ---- float formatting divergences from std::to_chars (%.15g) ----
        floatCaseLimit("lim.float_1e_4", dbits(1e-4));
        floatCaseLimit("lim.float_1e5", dbits(1e5));
        floatCaseLimit("lim.float_1e14", dbits(1e14));
        floatCaseLimit("lim.float_1_2345678901234567", dbits(1.2345678901234567));
        floatCaseLimit("lim.float_1_7976931348623157e308",
                       dbits(1.7976931348623157e308));
        floatCaseLimit("lim.float_2p2250738585072014em308",
                       dbits(2.2250738585072014e-308));
        // Parsing a huge integer that falls back to Float: token
        // 9223372036854775808 -> Float 9223372036854775808.0; reference
        // to_chars prints it in full, %.15g prints a 15-digit exponent form.
        {
            a.movImm(X0, dbits(9223372036854775808.0));
            a.bl("h_rt_json_float");
            store("g_node", X0);
            std::string ours = our_float_str(9223372036854775808.0);
            std::string refs = h::json_number_to_string(9223372036854775808.0);
            limitations += "  lim.parse_bigint_float: module=\"" + ours +
                           "\" reference=\"" + refs + "\"\n";
            stringifyNode("lim.parse_bigint_float", "g_node", ours);
        }
        // The same via json_parse: reference parses as Ok(Float), module
        // also parses to Float but formats differently.
        {
            std::string input = "9223372036854775808";
            std::string ours = our_float_str(9223372036854775808.0);
            parseCaseCustom("lim.parse_int_overflow_to_float", input,
                            "lim.parse_int_overflow_to_float=OK " + ours);
            auto r = h::json_parse(input);
            limitations += "  lim.parse_int_overflow_to_float: module=\"" + ours +
                           "\" reference=\"" + r.unwrap().to_string() + "\"\n";
        }
        // ---- extreme finite values accepted by parse_float, formatted by %.15g ----
        {
            struct LimitParse {
                const char* name;
                std::string input;
            };
            std::vector<LimitParse> lp = {
                {"lim.dbl_max_parse", "1.7976931348623157e308"},
                {"lim.dbl_min_parse", "2.2250738585072014e-308"},
                {"lim.neg_int_overflow", "-9223372036854775809"},
            };
            for (auto& t : lp) {
                auto r = h::json_parse(t.input);
                if (!r.is_ok()) {
                    std::cerr << "HARNESS BUG: limit parse input rejected by "
                                 "reference: "
                              << t.input << "\n";
                    std::exit(2);
                }
                std::string ours = our_float_str(r.unwrap().f);
                parseCaseCustom(t.name, t.input,
                                std::string(t.name) + "=OK " + ours);
                limitations += std::string("  ") + t.name + ": module=\"OK " +
                               ours + "\" reference=\"OK " +
                               r.unwrap().to_string() + "\"\n";
            }
        }
        floatCaseLimit("lim.float_5e_324", dbits(5e-324));

        // ---- float underflow / subnormal rejection (h_rt_str_parse_float) ----
        struct UnderflowCase {
            const char* name;
            std::string input;
        };
        std::vector<UnderflowCase> under = {
            {"lim.underflow_1e_400", "1e-400"},
            {"lim.underflow_1e_324", "1e-324"},
            {"lim.subnormal_1e_323", "1e-323"},
            {"lim.subnormal_4_9e_324", "4.9e-324"},
            {"lim.subnormal_1e_308", "1e-308"},
        };
        for (auto& t : under) {
            std::string err = "JSON parse error at byte " +
                              std::to_string(t.input.size()) +
                              ": number out of range";
            parseCaseCustom(t.name, t.input, std::string(t.name) + "=ERR " + err);
            auto r = h::json_parse(t.input);
            std::string refs = r.is_ok() ? ("OK " + r.unwrap().to_string())
                                         : ("ERR " + r.unwrap_err());
            limitations += std::string("  ") + t.name + ": module=\"ERR " + err +
                           "\" reference=\"" + refs + "\"\n";
        }
    }

    void sectionAbi() {
        // Prepare ABI fixtures (data must exist before emitAbiCheck runs).
        std::string abiText = a.addString("{\"a\":[1,2],\"b\":\"x\"}");
        std::string abiArrText = a.addString("[1,2]");
        std::string abiStr = a.addString("x");
        std::string abiKey = a.addString("a");
        loadStr(X0, abiText);
        a.bl("h_rt_json_parse");
        store("g_res", X0);
        load(X10, "g_res");
        a.ldr(X0, X10, 8);
        store("g_abi_node", X0);
        loadStr(X0, abiArrText);
        a.bl("h_rt_json_parse");
        store("g_res", X0);
        load(X10, "g_res");
        a.ldr(X0, X10, 8);
        store("g_abi_arrnode", X0);
        // raw array [json_int(1)]
        a.movz(X0, 0);
        a.bl("h_rt_arr_new");
        store("g_arr", X0);
        a.movz(X0, 1);
        a.bl("h_rt_json_int");
        store("g_val", X0);
        load(X0, "g_arr");
        load(X1, "g_val");
        a.bl("h_rt_arr_push");
        store("g_abi_arr", X0);
        // map {"a": json_int(1)}
        a.movz(X0, 0);
        a.bl("h_rt_map_new");
        store("g_map", X0);
        load(X0, "g_map");
        loadStr(X1, abiKey);
        load(X2, "g_val");
        a.movAbs(X3, "h_rt_str_eq");
        a.bl("h_rt_map_set");
        load(X10, "g_map");
        store("g_abi_map", X10);
        (void)abiStr;

        a.bl("test_abi_check");
        store("g_abi_mismatch", X0);
        printLit("abi.mismatches=");
        load(X0, "g_abi_mismatch");
        a.bl("h_rt_print_int");
        printLit("\n");
        expected += "abi.mismatches=0\n";
    }

    void emitAllTests() {
        a.bind("_start");
        sectionConstructors();
        sectionParse();
        sectionPretty();
        sectionEq();
        sectionPredicates();
        sectionAccessors();
        sectionGetAtLen();
        sectionCloning();
        sectionAliases();
        sectionKnownLimits();
        sectionAbi();
        // Exit cleanly (no emitNativeStart/_start wrapper in this test).
        a.movz(X0, 0);
        a.bl("h_rt_exit");
    }
};

// ---------------------------------------------------------------------------
// ABI preservation check: sets x19-x28 sentinels, calls every public
// h_rt_json_* label, then checks SP and all sentinels.
// ---------------------------------------------------------------------------
void emitAbiCheck(Asm& a) {
    const std::vector<int> regs = {X19, X20, X21, X22, X23, X24,
                                   X25, X26, X27, X28};
    const uint64_t sent[10] = {0x5A01, 0x5A02, 0x5A03, 0x5A04, 0x5A05,
                               0x5A06, 0x5A07, 0x5A08, 0x5A09, 0x5A0A};
    std::string abiStr = a.addString("x");
    std::string abiKey = a.addString("a");
    std::string abiBad = a.addString("{bad}");
    a.bind("test_abi_check");
    saveRegs(a, regs);
    a.addi(X10, SP, 0);
    a.movAbs(X9, "g_sp_before");
    a.str(X10, X9, 0);
    for (int i = 0; i < 10; ++i) a.movImm(regs[i], sent[i]);

    auto loadG = [&](int reg, const char* g) {
        a.movAbs(reg, g);
        a.ldr(reg, reg, 0);
    };
    auto loadStr = [&](int reg, const std::string& lbl) {
        a.movAbs(reg, lbl);
        a.addi(reg, reg, 8);
    };
    auto call0 = [&](const char* label) { a.bl(label); };
    auto callNode = [&](const char* label, const char* nodeG) {
        loadG(X0, nodeG);
        a.bl(label);
    };

    // Constructors.
    call0("h_rt_json_null");
    a.movz(X0, 1);
    call0("h_rt_json_bool");
    a.movImm(X0, static_cast<uint64_t>(-42));
    call0("h_rt_json_int");
    a.movImm(X0, dbits(1.5));
    call0("h_rt_json_float");
    loadStr(X0, abiStr);
    call0("h_rt_json_string");
    loadG(X0, "g_abi_arr");
    call0("h_rt_json_array");
    loadG(X0, "g_abi_map");
    call0("h_rt_json_object");
    // Parse (valid and invalid input).
    loadStr(X0, abiStr);
    call0("h_rt_json_parse");
    loadStr(X0, abiBad);
    call0("h_rt_json_parse");
    // Stringify + aliases.
    callNode("h_rt_json_stringify", "g_abi_node");
    callNode("h_rt_json_stringify_pretty", "g_abi_node");
    callNode("h_rt_json_to_string", "g_abi_node");
    callNode("h_rt_json_to_pretty", "g_abi_node");
    // Equality.
    loadG(X0, "g_abi_node");
    loadG(X1, "g_abi_node");
    a.bl("h_rt_json_eq");
    // Predicates.
    const char* isLabels[7] = {
        "h_rt_json_is_null",  "h_rt_json_is_bool",  "h_rt_json_is_int",
        "h_rt_json_is_float", "h_rt_json_is_string", "h_rt_json_is_array",
        "h_rt_json_is_object",
    };
    for (int i = 0; i < 7; ++i) callNode(isLabels[i], "g_abi_node");
    // Accessors.
    callNode("h_rt_json_as_bool", "g_abi_node");
    callNode("h_rt_json_as_int", "g_abi_node");
    callNode("h_rt_json_as_float", "g_abi_node");
    callNode("h_rt_json_as_string", "g_abi_node");
    callNode("h_rt_json_as_array", "g_abi_arrnode");
    callNode("h_rt_json_as_array", "g_abi_node");  // None path
    callNode("h_rt_json_as_object", "g_abi_node");
    callNode("h_rt_json_as_object", "g_abi_arrnode");  // None path
    // get / at / len.
    loadG(X0, "g_abi_node");
    loadStr(X1, abiKey);
    a.bl("h_rt_json_get");
    loadG(X0, "g_abi_arrnode");
    a.movz(X1, 0);
    a.bl("h_rt_json_at");
    callNode("h_rt_json_len", "g_abi_node");

    // Check SP.
    a.addi(X10, SP, 0);
    a.movAbs(X9, "g_sp_before");
    a.ldr(X11, X9, 0);
    a.cmp(X10, X11);
    std::string spOk = a.newLabel("abi_spok");
    std::string spDone = a.newLabel("abi_spdone");
    a.bcond(EQ, spOk);
    a.movz(X12, 1);
    a.b(spDone);
    a.bind(spOk);
    a.movz(X12, 0);
    a.bind(spDone);
    // Check sentinels (X12 accumulates mismatches).
    for (int i = 0; i < 10; ++i) {
        std::string ok = a.newLabel("abi_ok");
        a.movImm(X10, sent[i]);
        a.cmp(regs[i], X10);
        a.bcond(EQ, ok);
        a.addi(X12, X12, 1);
        a.bind(ok);
    }
    a.mov(X0, X12);
    restoreRegs(a, regs);
    a.ret();
}

// ---------------------------------------------------------------------------
// tests/run/json_builtins.hy reproduction (separate ELF)
// ---------------------------------------------------------------------------
void emitBuiltins(Asm& a) {
    const std::vector<std::string> globals = {
        "g_res", "g_node", "g_arr", "g_arr2", "g_val", "g_map",
        "g_map2", "g_built", "g_other", "g_tmp", "g_sum", "g_str",
    };
    for (auto& g : globals) a.addGlobal(g, 0);

    auto printStatic = [&](const std::string& s) {
        std::string lbl = a.addString(s);
        a.movAbs(X0, lbl);
        a.addi(X0, X0, 8);
        a.bl("h_rt_print_str");
    };
    auto store = [&](const std::string& g, int reg) {
        a.movAbs(X9, g);
        a.str(reg, X9, 0);
    };
    auto load = [&](int reg, const std::string& g) {
        a.movAbs(X9, g);
        a.ldr(reg, X9, 0);
    };
    auto loadStr = [&](int reg, const std::string& lbl) {
        a.movAbs(reg, lbl);
        a.addi(reg, reg, 8);
    };
    auto newline = [&]() { printStatic("\n"); };

    // Helpers to push a Json node (already in a global) into an array global.
    auto pushNode = [&](const std::string& arrG, const std::string& valG) {
        load(X0, arrG);
        load(X1, valG);
        a.bl("h_rt_arr_push");
        store(arrG, X0);
    };
    auto mapSetNode = [&](const std::string& mapG, const std::string& keyLbl,
                          const std::string& valG) {
        load(X0, mapG);
        loadStr(X1, keyLbl);
        load(X2, valG);
        a.movAbs(X3, "h_rt_str_eq");
        a.bl("h_rt_map_set");
    };

    std::string lblName = a.addString("name");
    std::string lblVersion = a.addString("version");
    std::string lblTags = a.addString("tags");
    std::string lblOk = a.addString("ok");
    std::string lblNothing = a.addString("nothing");
    std::string lblPi = a.addString("pi");
    std::string lblMissing = a.addString("missing");
    std::string lblX = a.addString("x");
    std::string lblA = a.addString("a");
    std::string lblB = a.addString("b");

    a.bind("_start");

    // ---- match json_parse(text) ----
    std::string textLbl = a.addString(
        "{\"name\": \"hydrogen\", \"version\": 1, \"tags\": [\"fast\", \"light\"], "
        "\"ok\": true, \"nothing\": null, \"pi\": 3.5}");
    loadStr(X0, textLbl);
    a.bl("h_rt_json_parse");
    store("g_res", X0);
    load(X10, "g_res");
    a.ldr(X11, X10, 0);
    std::string firstOk = a.newLabel("b_ok");
    std::string firstDone = a.newLabel("b_done");
    std::string firstErr = a.newLabel("b_err");
    a.cbz(X11, firstOk);
    a.b(firstErr);
    a.bind(firstOk);
    // j = payload
    load(X10, "g_res");
    a.ldr(X0, X10, 8);
    store("g_node", X0);

    // println("{}", j)
    load(X0, "g_node");
    a.bl("h_rt_json_stringify");
    a.bl("h_rt_print_str");
    newline();

    // println("name={} ver={} pi={}", ...)
    printStatic("name=");
    load(X0, "g_node");
    loadStr(X1, lblName);
    a.bl("h_rt_json_get");
    a.ldr(X0, X0, 8);
    a.bl("h_rt_json_as_string");
    a.ldr(X0, X0, 8);
    a.bl("h_rt_print_str");
    printStatic(" ver=");
    load(X0, "g_node");
    loadStr(X1, lblVersion);
    a.bl("h_rt_json_get");
    a.ldr(X0, X0, 8);
    a.bl("h_rt_json_as_int");
    a.ldr(X0, X0, 8);
    a.bl("h_rt_print_int");
    printStatic(" pi=");
    load(X0, "g_node");
    loadStr(X1, lblPi);
    a.bl("h_rt_json_get");
    a.ldr(X0, X0, 8);
    a.bl("h_rt_json_as_float");
    a.ldr(X0, X0, 8);
    a.bl("h_rt_float_to_str");
    a.bl("h_rt_print_str");
    newline();

    // println("tags={} first={} no={}", ...)
    printStatic("tags=");
    load(X0, "g_node");
    loadStr(X1, lblTags);
    a.bl("h_rt_json_get");
    a.ldr(X0, X0, 8);
    a.bl("h_rt_json_len");
    a.bl("h_rt_print_int");
    printStatic(" first=");
    load(X0, "g_node");
    loadStr(X1, lblTags);
    a.bl("h_rt_json_get");
    a.ldr(X0, X0, 8);
    a.movz(X1, 0);
    a.bl("h_rt_json_at");
    a.ldr(X0, X0, 8);
    a.bl("h_rt_json_as_string");
    a.ldr(X0, X0, 8);
    a.bl("h_rt_print_str");
    printStatic(" no=");
    load(X0, "g_node");
    loadStr(X1, lblMissing);
    a.bl("h_rt_json_get");
    a.ldr(X9, X0, 0);
    a.cmpi(X9, 1);
    a.cset(X0, EQ);
    a.bl("h_rt_print_bool");
    newline();

    // println("ok={} null={}", ...)
    printStatic("ok=");
    load(X0, "g_node");
    loadStr(X1, lblOk);
    a.bl("h_rt_json_get");
    a.ldr(X0, X0, 8);
    a.bl("h_rt_json_as_bool");
    a.ldr(X0, X0, 8);
    a.bl("h_rt_print_bool");
    printStatic(" null=");
    load(X0, "g_node");
    loadStr(X1, lblNothing);
    a.bl("h_rt_json_get");
    a.ldr(X0, X0, 8);
    a.bl("h_rt_json_is_null");
    a.bl("h_rt_print_bool");
    newline();

    // println("pretty:\n{}", j.to_pretty())
    printStatic("pretty:\n");
    load(X0, "g_node");
    a.bl("h_rt_json_stringify_pretty");
    a.bl("h_rt_print_str");
    newline();

    // built = json_object(Map { "b": json_int(2), "a": json_array([...]) })
    a.movz(X0, 0);
    a.bl("h_rt_arr_new");
    store("g_arr", X0);
    // json_bool(true)
    a.movz(X0, 1);
    a.bl("h_rt_json_bool");
    store("g_val", X0);
    pushNode("g_arr", "g_val");
    // json_string("x")
    loadStr(X0, lblX);
    a.bl("h_rt_json_string");
    store("g_val", X0);
    pushNode("g_arr", "g_val");
    // json_null()
    a.bl("h_rt_json_null");
    store("g_val", X0);
    pushNode("g_arr", "g_val");
    // json_float(1.5)
    a.movImm(X0, dbits(1.5));
    a.bl("h_rt_json_float");
    store("g_val", X0);
    pushNode("g_arr", "g_val");
    // json_array(arr)
    load(X0, "g_arr");
    a.bl("h_rt_json_array");
    store("g_other", X0);  // reuse g_other temporarily for arr node
    // map
    a.movz(X0, 0);
    a.bl("h_rt_map_new");
    store("g_map", X0);
    // "b": json_int(2)
    a.movz(X0, 2);
    a.bl("h_rt_json_int");
    store("g_val", X0);
    mapSetNode("g_map", lblB, "g_val");
    // "a": array node
    mapSetNode("g_map", lblA, "g_other");
    // json_object(map)
    load(X0, "g_map");
    a.bl("h_rt_json_object");
    store("g_built", X0);
    printStatic("built=");
    load(X0, "g_built");
    a.bl("h_rt_json_stringify");
    a.bl("h_rt_print_str");
    newline();

    // eq: built == json_object(Map { "a": [...], "b": json_int(2) })
    a.movz(X0, 0);
    a.bl("h_rt_arr_new");
    store("g_arr2", X0);
    a.movz(X0, 1);
    a.bl("h_rt_json_bool");
    store("g_val", X0);
    pushNode("g_arr2", "g_val");
    loadStr(X0, lblX);
    a.bl("h_rt_json_string");
    store("g_val", X0);
    pushNode("g_arr2", "g_val");
    a.bl("h_rt_json_null");
    store("g_val", X0);
    pushNode("g_arr2", "g_val");
    a.movImm(X0, dbits(1.5));
    a.bl("h_rt_json_float");
    store("g_val", X0);
    pushNode("g_arr2", "g_val");
    load(X0, "g_arr2");
    a.bl("h_rt_json_array");
    store("g_other", X0);
    a.movz(X0, 0);
    a.bl("h_rt_map_new");
    store("g_map2", X0);
    a.movz(X0, 2);
    a.bl("h_rt_json_int");
    store("g_val", X0);
    mapSetNode("g_map2", lblB, "g_val");
    mapSetNode("g_map2", lblA, "g_other");
    load(X0, "g_map2");
    a.bl("h_rt_json_object");
    store("g_other", X0);
    load(X0, "g_built");
    load(X1, "g_other");
    a.bl("h_rt_json_eq");
    store("g_tmp", X0);
    printStatic("eq=");
    load(X0, "g_tmp");
    a.bl("h_rt_print_bool");
    newline();
    a.b(firstDone);

    a.bind(firstErr);
    printStatic("parse_err=");
    load(X10, "g_res");
    a.ldr(X0, X10, 8);
    a.bl("h_rt_print_str");
    newline();
    a.bind(firstDone);

    // ---- match json_parse("{bad}") ----
    std::string badLbl = a.addString("{bad}");
    loadStr(X0, badLbl);
    a.bl("h_rt_json_parse");
    store("g_res", X0);
    load(X10, "g_res");
    a.ldr(X11, X10, 0);
    std::string badOk = a.newLabel("b_badok");
    std::string badDone = a.newLabel("b_baddone");
    std::string badErr = a.newLabel("b_baderr");
    a.cbz(X11, badOk);
    printStatic("bad_err=");
    load(X10, "g_res");
    a.ldr(X0, X10, 8);
    a.bl("h_rt_print_str");
    newline();
    a.b(badDone);
    a.bind(badOk);
    printStatic("unexpected ok\n");
    a.bind(badDone);

    // ---- match json_parse("[1, 2, 3]") ----
    std::string arrLbl = a.addString("[1, 2, 3]");
    loadStr(X0, arrLbl);
    a.bl("h_rt_json_parse");
    store("g_res", X0);
    load(X10, "g_res");
    a.ldr(X11, X10, 0);
    std::string arrOk = a.newLabel("b_arrok");
    std::string arrDone = a.newLabel("b_arrdone");
    std::string arrErr = a.newLabel("b_arrerr");
    a.cbz(X11, arrOk);
    a.b(arrErr);
    a.bind(arrOk);
    load(X10, "g_res");
    a.ldr(X0, X10, 8);
    store("g_node", X0);
    load(X0, "g_node");
    a.bl("h_rt_json_as_array");
    a.ldr(X0, X0, 8);
    store("g_arr", X0);
    // sum loop: X21 = arr, X22 = i, X23 = len, X24 = sum
    load(X10, "g_arr");
    a.ldr(X21, X10, 0);  // len
    a.movz(X22, 0);      // i
    a.movz(X23, 0);      // sum
    std::string sumLoop = a.newLabel("b_sumloop");
    std::string sumDone = a.newLabel("b_sumdone");
    a.bind(sumLoop);
    a.cmp(X22, X21);
    a.bcond(GE, sumDone);
    load(X10, "g_arr");
    a.addi(X10, X10, 16);
    a.ldrReg(X0, X10, X22);
    a.bl("h_rt_json_as_int");
    a.ldr(X0, X0, 8);
    a.add(X23, X23, X0);
    a.addi(X22, X22, 1);
    a.b(sumLoop);
    a.bind(sumDone);
    store("g_sum", X23);
    printStatic("sum=");
    load(X0, "g_sum");
    a.bl("h_rt_print_int");
    printStatic(" len=");
    load(X0, "g_node");
    a.bl("h_rt_json_len");
    a.bl("h_rt_print_int");
    newline();
    a.b(arrDone);
    a.bind(arrErr);
    printStatic("err=");
    load(X10, "g_res");
    a.ldr(X0, X10, 8);
    a.bl("h_rt_print_str");
    newline();
    a.bind(arrDone);

    // ---- let unicode = json_parse("\"h\\u00e9 \\ud83d\\ude00\"") ----
    std::string uniLbl = a.addString("\"h\\u00e9 \\ud83d\\ude00\"");
    loadStr(X0, uniLbl);
    a.bl("h_rt_json_parse");
    store("g_res", X0);
    load(X10, "g_res");
    a.ldr(X11, X10, 0);
    std::string uOk = a.newLabel("b_uok");
    std::string uDone = a.newLabel("b_udone");
    std::string uErr = a.newLabel("b_uerr");
    a.cbz(X11, uOk);
    printStatic("uerr=");
    load(X10, "g_res");
    a.ldr(X0, X10, 8);
    a.bl("h_rt_print_str");
    newline();
    a.b(uDone);
    a.bind(uOk);
    printStatic("u=");
    load(X10, "g_res");
    a.ldr(X0, X10, 8);
    a.bl("h_rt_json_as_string");
    a.ldr(X0, X0, 8);
    a.bl("h_rt_print_str");
    newline();
    a.bind(uDone);
    a.movz(X0, 0);
    a.bl("h_rt_exit");
}

// ---------------------------------------------------------------------------
// ELF write + run helper
// ---------------------------------------------------------------------------
struct ElfRun {
    bool ran = false;
    int status = -1;
    std::string out;
};

ElfRun runElf(const std::vector<uint8_t>& bytes, const std::string& tag) {
    ElfRun r;
    std::string path = "/tmp/rt_json_test_" + tag + "_" +
                       std::to_string(static_cast<long>(::getpid()));
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (!f) {
            std::cerr << "FAIL: cannot open " << path << " for writing\n";
            return r;
        }
        f.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
        if (!f) {
            std::cerr << "FAIL: cannot write ELF\n";
            return r;
        }
    }
    if (::chmod(path.c_str(), 0755) != 0) {
        std::cerr << "FAIL: chmod failed\n";
        ::unlink(path.c_str());
        return r;
    }
    FILE* p = ::popen(path.c_str(), "r");
    if (!p) {
        std::cerr << "FAIL: popen failed\n";
        ::unlink(path.c_str());
        return r;
    }
    r.ran = true;
    char buf[8192];
    size_t n;
    while ((n = ::fread(buf, 1, sizeof(buf), p)) > 0) r.out.append(buf, n);
    r.status = ::pclose(p);
    ::unlink(path.c_str());
    return r;
}

bool statusOk(int st) {
    return st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

}  // namespace

int main(int argc, char** argv) {
    bool dump = false;
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--dump") dump = true;

    bool allOk = true;

    // =====================================================================
    // 1. json_builtins.hy reproduction vs tests/run/json_builtins.out
    // =====================================================================
    {
        Asm a;
        emitNativeRuntime(a);
        emitNativeStrRuntime(a);
        emitNativeFloatRuntime(a);
        emitNativeMapRuntime(a);
        emitNativeJsonRuntime(a);
        emitBuiltins(a);
        auto img = a.buildElf("_start");
        ElfRun run = runElf(img.bytes, "builtins");
        std::string expected;
        {
            std::ifstream f("tests/run/json_builtins.out", std::ios::binary);
            if (!f) {
                std::cerr << "FAIL: cannot read tests/run/json_builtins.out "
                             "(run from the repository root)\n";
                return 2;
            }
            std::ostringstream ss;
            ss << f.rdbuf();
            expected = ss.str();
        }
        bool ok = run.ran && statusOk(run.status) && run.out == expected;
        if (!run.ran || !statusOk(run.status)) {
            std::cout << "builtins ELF run failed: status " << run.status << "\n";
        }
        if (run.out != expected) {
            reportDiff(expected, run.out);
        }
        if (dump) {
            std::cout << "----- builtins stdout (" << run.out.size()
                      << " bytes) -----\n"
                      << run.out << "----- end -----\n";
        }
        if (ok) {
            std::cout << "PASS: json_builtins replica matches "
                         "tests/run/json_builtins.out byte-for-byte ("
                      << expected.size() << " bytes, " << img.bytes.size()
                      << "-byte ELF)\n";
        } else {
            std::cout << "FAIL: json_builtins replica does not match "
                         "tests/run/json_builtins.out\n";
            allOk = false;
        }
    }

    // =====================================================================
    // 2. Wide-coverage trace compared against generated expected output
    // =====================================================================
    {
        Asm a;
        emitNativeRuntime(a);
        emitNativeStrRuntime(a);
        emitNativeFloatRuntime(a);
        emitNativeMapRuntime(a);
        emitNativeJsonRuntime(a);
        for (const auto& g : kTraceGlobals) a.addGlobal(g, 0);
        emitAbiCheck(a);
        TB tb(a);
        tb.emitAllTests();
        auto img = a.buildElf("_start");
        ElfRun run = runElf(img.bytes, "trace");
        bool ok = run.ran && statusOk(run.status) && run.out == tb.expected;
        if (!run.ran || !statusOk(run.status)) {
            std::cout << "trace ELF run failed: status " << run.status << "\n";
        }
        if (run.out != tb.expected) {
            reportDiff(tb.expected, run.out);
        }
        if (dump) {
            std::cout << "----- trace stdout (" << run.out.size()
                      << " bytes) -----\n"
                      << run.out << "----- end -----\n";
        }
        size_t lines = 0;
        for (char c : tb.expected)
            if (c == '\n') ++lines;
        if (ok) {
            std::cout << "PASS: rt_json_test trace: " << lines << " lines, "
                      << tb.expected.size() << " output bytes, ELF "
                      << img.bytes.size() << " bytes\n";
        } else {
            std::cout << "FAIL: rt_json_test trace\n";
            allOk = false;
        }
        std::cout << "\nKnown limitations vs runtime/h_runtime.hpp reference "
                     "(documented; asserted as specified module behaviour):\n"
                  << tb.limitations;
    }

    if (allOk) std::cout << "\nALL PASS\n";
    else std::cout << "\nFAILURES PRESENT\n";
    return allOk ? 0 : 1;
}
