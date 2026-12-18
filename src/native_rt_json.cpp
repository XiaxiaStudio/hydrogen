#include "native_rt_json.hpp"

#include <initializer_list>
#include <string>

// JSON runtime for the Hydrogen native backend, emitted as AArch64 machine
// code.  See native_rt_json.hpp for the value layout, ABI, label contracts,
// parser/stringifier semantics and known limitations.
//
// Everything here is pure AArch64 code built through a64::Asm.  The module
// only calls helpers provided by the other native runtime modules
// (emitNativeRuntime, emitNativeStrRuntime, emitNativeFloatRuntime and
// emitNativeMapRuntime) plus its own internal h_rt_json__* helpers.

namespace {

using namespace a64;

// ---------------------------------------------------------------------------
// Code emission helpers
// ---------------------------------------------------------------------------

void saveRegs(Asm& a, std::initializer_list<int> regs) {
    a.stpPre(X29, X30, SP, -16);
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    if (bytes) a.subi(SP, SP, static_cast<uint32_t>(bytes));
    size_t i = 0;
    for (int r : regs) {
        a.str(r, SP, static_cast<uint32_t>(i * 8));
        ++i;
    }
}

void restoreRegs(Asm& a, std::initializer_list<int> regs) {
    size_t bytes = regs.size() * 8;
    bytes = (bytes + 15) / 16 * 16;
    size_t i = 0;
    for (int r : regs) {
        a.ldr(r, SP, static_cast<uint32_t>(i * 8));
        ++i;
    }
    if (bytes) a.addi(SP, SP, static_cast<uint32_t>(bytes));
    a.ldpPost(X29, X30, SP, 16);
}

// Static error/format strings owned by this module.  Each is emitted with
// addString(), so the H String pointer is label + 8 and its length sits at
// [label].
struct JsonData {
    std::string errPrefix;        // "JSON parse error at byte "
    std::string errColon;         // ": "
    std::string unexpectedPrefix; // "unexpected character '"
    std::string msgExpectedString;
    std::string msgUnterminatedEscape;
    std::string msgInvalidHex;
    std::string msgIncompleteUnicode;
    std::string msgUnpairedHigh;
    std::string msgInvalidLow;
    std::string msgUnpairedLow;
    std::string msgInvalidEscape;
    std::string msgUnterminatedString;
    std::string msgUnescapedControl;
    std::string msgInvalidNumber;
    std::string msgLeadingZero;
    std::string msgInvalidFraction;
    std::string msgInvalidExponent;
    std::string msgNumberOutOfRange;
    std::string msgUnexpectedEnd;
    std::string msgInvalidLiteral;
    std::string msgUnterminatedArray;
    std::string msgExpectedCommaBracket;
    std::string msgExpectedObjKey;
    std::string msgExpectedColon;
    std::string msgUnterminatedObject;
    std::string msgExpectedCommaBrace;
    std::string msgNestingTooDeep;
    std::string msgTrailing;
    std::string litNull;   // "null"
    std::string litTrue;   // "true"
    std::string litFalse;  // "false"
    std::string dotZero;   // ".0"
};

JsonData emitData(Asm& a) {
    JsonData d;
    d.errPrefix = a.addString("JSON parse error at byte ");
    d.errColon = a.addString(": ");
    d.unexpectedPrefix = a.addString("unexpected character '");
    d.msgExpectedString = a.addString("expected string");
    d.msgUnterminatedEscape = a.addString("unterminated escape sequence");
    d.msgInvalidHex = a.addString("invalid hex digit in unicode escape");
    d.msgIncompleteUnicode = a.addString("incomplete unicode escape");
    d.msgUnpairedHigh = a.addString("unpaired high surrogate");
    d.msgInvalidLow = a.addString("invalid low surrogate");
    d.msgUnpairedLow = a.addString("unpaired low surrogate");
    d.msgInvalidEscape = a.addString("invalid escape sequence");
    d.msgUnterminatedString = a.addString("unterminated string");
    d.msgUnescapedControl = a.addString("unescaped control character in string");
    d.msgInvalidNumber = a.addString("invalid number");
    d.msgLeadingZero = a.addString("leading zero in number");
    d.msgInvalidFraction = a.addString("invalid fraction");
    d.msgInvalidExponent = a.addString("invalid exponent");
    d.msgNumberOutOfRange = a.addString("number out of range");
    d.msgUnexpectedEnd = a.addString("unexpected end of input");
    d.msgInvalidLiteral = a.addString("invalid literal");
    d.msgUnterminatedArray = a.addString("unterminated array");
    d.msgExpectedCommaBracket = a.addString("expected ',' or ']' in array");
    d.msgExpectedObjKey = a.addString("expected object key string");
    d.msgExpectedColon = a.addString("expected ':' after object key");
    d.msgUnterminatedObject = a.addString("unterminated object");
    d.msgExpectedCommaBrace = a.addString("expected ',' or '}' in object");
    d.msgNestingTooDeep = a.addString("nesting too deep");
    d.msgTrailing = a.addString("unexpected trailing characters");
    d.litNull = a.addString("null");
    d.litTrue = a.addString("true");
    d.litFalse = a.addString("false");
    d.dotZero = a.addString(".0");
    return d;
}

// Emits `x0 = ctxReg; x1 = msgLabel+8; bl h_rt_json__fail; b target`.
void emitFailTo(Asm& a, const JsonData& /*d*/, int ctxReg, const std::string& msgLabel,
                const std::string& target) {
    a.mov(X0, ctxReg);
    a.movAbs(X1, msgLabel);
    a.addi(X1, X1, 8);
    a.bl("h_rt_json__fail");
    a.b(target);
}

// ---------------------------------------------------------------------------
// Node / Result allocation helper
// ---------------------------------------------------------------------------

// h_rt_json__alloc_node(x0 = tag, x1 = payload) -> x0 = 16-byte block
// Shared by JSON node constructors and Result blocks (same layout).
void emitNodeHelper(Asm& a) {
    a.bind("h_rt_json__alloc_node");
    saveRegs(a, {X19, X20});
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.movz(X0, 16);
    a.bl("h_rt_alloc");
    a.str(X19, X0, 0);
    a.str(X20, X0, 8);
    restoreRegs(a, {X19, X20});
    a.ret();
}

// ---------------------------------------------------------------------------
// Constructors
// ---------------------------------------------------------------------------

void emitConstructors(Asm& a) {
    // The constructors below tail-call h_rt_json__alloc_node, which saves
    // X29/X30 itself: tail branches preserve the caller's LR (a plain
    // `bl` + `ret` here would overwrite X30 and loop forever).

    // h_rt_json_null() -> x0 = node
    a.bind("h_rt_json_null");
    a.movz(X0, 0);
    a.movz(X1, 0);
    a.b("h_rt_json__alloc_node");

    // h_rt_json_bool(x0 = 0/1) -> x0 = node (payload normalized to 0/1)
    a.bind("h_rt_json_bool");
    a.cmpi(X0, 0);
    a.cset(X0, NE);
    a.mov(X1, X0);
    a.movz(X0, 1);
    a.b("h_rt_json__alloc_node");

    // h_rt_json_int(x0 = Int) -> x0 = node
    a.bind("h_rt_json_int");
    a.mov(X1, X0);
    a.movz(X0, 2);
    a.b("h_rt_json__alloc_node");

    // h_rt_json_float(x0 = double bits) -> x0 = node
    a.bind("h_rt_json_float");
    a.mov(X1, X0);
    a.movz(X0, 3);
    a.b("h_rt_json__alloc_node");

    // h_rt_json_string(x0 = String) -> x0 = node
    a.bind("h_rt_json_string");
    a.mov(X1, X0);
    a.movz(X0, 4);
    a.b("h_rt_json__alloc_node");

    // h_rt_json_array(x0 = Array<Json>) -> x0 = node (copies the array)
    a.bind("h_rt_json_array");
    saveRegs(a, {});
    a.bl("h_rt_arr_clone_shallow");  // x0 = copied array
    a.mov(X1, X0);
    a.movz(X0, 5);
    a.bl("h_rt_json__alloc_node");
    restoreRegs(a, {});
    a.ret();

    // h_rt_json_object(x0 = Map<String,Json>) -> x0 = node (copies the map)
    a.bind("h_rt_json_object");
    saveRegs(a, {});
    a.movAbs(X1, "h_rt_str_eq");
    a.movz(X2, 0);
    a.movz(X3, 0);
    a.bl("h_rt_map_clone");
    a.mov(X1, X0);
    a.movz(X0, 6);
    a.bl("h_rt_json__alloc_node");
    restoreRegs(a, {});
    a.ret();
}

// ---------------------------------------------------------------------------
// Parser internals
// ---------------------------------------------------------------------------

// h_rt_json__fail(x0 = ctx, x1 = message String ptr) -> x0 = 0
// If ctx->err is unset, builds "JSON parse error at byte <pos>: <msg>" and
// stores it in ctx->err.  Always returns 0.
void emitFailHelper(Asm& a, const JsonData& d) {
    a.bind("h_rt_json__fail");
    saveRegs(a, {X19, X20, X21});
    a.mov(X19, X0);  // ctx
    a.mov(X20, X1);  // message String
    a.ldr(X9, X19, 24);
    std::string already = a.newLabel("jfail_already");
    a.cbnz(X9, already);
    a.ldr(X0, X19, 16);        // pos
    a.bl("h_rt_i64_to_str");   // x0 = posStr
    a.mov(X1, X0);
    a.movAbs(X0, d.errPrefix);
    a.addi(X0, X0, 8);
    a.bl("h_rt_str_concat");   // "JSON parse error at byte <pos>"
    a.mov(X21, X0);
    a.movAbs(X0, d.errColon);
    a.addi(X0, X0, 8);
    a.mov(X1, X20);
    a.bl("h_rt_str_concat");   // ": <msg>"
    a.mov(X1, X0);
    a.mov(X0, X21);
    a.bl("h_rt_str_concat");
    a.str(X0, X19, 24);
    a.bind(already);
    a.movz(X0, 0);
    restoreRegs(a, {X19, X20, X21});
    a.ret();
}

// h_rt_json__skipws(x0 = ctx): advances ctx->pos past JSON whitespace.
// Leaf: clobbers x9-x13 only.
void emitSkipWs(Asm& a) {
    a.bind("h_rt_json__skipws");
    a.ldr(X9, X0, 16);   // pos
    a.ldr(X10, X0, 8);   // len
    a.ldr(X11, X0, 0);   // s
    std::string loop = a.newLabel("jws_loop");
    std::string adv = a.newLabel("jws_adv");
    std::string done = a.newLabel("jws_done");
    a.bind(loop);
    a.cmp(X9, X10);
    a.bcond(GE, done);
    a.add(X12, X11, X9);
    a.ldrb(X13, X12, 0);
    a.cmpi(X13, 32);
    a.bcond(EQ, adv);
    a.cmpi(X13, 9);
    a.bcond(EQ, adv);
    a.cmpi(X13, 10);
    a.bcond(EQ, adv);
    a.cmpi(X13, 13);
    a.bcond(EQ, adv);
    a.b(done);
    a.bind(adv);
    a.addi(X9, X9, 1);
    a.b(loop);
    a.bind(done);
    a.str(X9, X0, 16);
    a.ret();
}

// h_rt_json__match_lit(x0 = s, x1 = pos, x2 = len, x3 = literal H String ptr)
//   -> x0 = 1 when s[pos..pos+litLen) == literal, else 0.
// Equivalent to s.compare(pos, litLen, lit) == 0 in the C++ parser.
void emitMatchLit(Asm& a) {
    a.bind("h_rt_json__match_lit");
    a.ldur(X9, X3, -8);  // litLen
    a.add(X10, X1, X9);  // pos + litLen
    std::string failL = a.newLabel("jml_fail");
    std::string loop = a.newLabel("jml_loop");
    std::string ok = a.newLabel("jml_ok");
    a.cmp(X10, X2);
    a.bcond(GT, failL);
    a.movz(X11, 0);  // i
    a.bind(loop);
    a.cmp(X11, X9);
    a.bcond(GE, ok);
    a.add(X12, X0, X1);
    a.add(X12, X12, X11);
    a.ldrb(X13, X12, 0);
    a.add(X12, X3, X11);
    a.ldrb(X14, X12, 0);
    a.cmp(X13, X14);
    a.bcond(NE, failL);
    a.addi(X11, X11, 1);
    a.b(loop);
    a.bind(ok);
    a.movz(X0, 1);
    a.ret();
    a.bind(failL);
    a.movz(X0, 0);
    a.ret();
}

// h_rt_json__readhex4(x0 = ctx) -> x0 = ok(0/1), x1 = value
// Mirrors JsonParser::readHex4: checks pos+4 <= len first ("incomplete
// unicode escape"), then consumes 4 bytes; a bad byte is consumed before
// failing ("invalid hex digit in unicode escape").
void emitReadHex4(Asm& a, const JsonData& d) {
    a.bind("h_rt_json__readhex4");
    saveRegs(a, {X19, X20, X21, X22});
    a.mov(X19, X0);       // ctx
    a.ldr(X20, X19, 16);  // pos
    a.ldr(X9, X19, 8);    // len
    a.addi(X10, X20, 4);
    std::string have = a.newLabel("jrh_have");
    std::string failInc = a.newLabel("jrh_incomplete");
    std::string loop = a.newLabel("jrh_loop");
    std::string done = a.newLabel("jrh_done");
    std::string invalid = a.newLabel("jrh_invalid");
    std::string lower = a.newLabel("jrh_lower");
    std::string got = a.newLabel("jrh_got");
    a.cmp(X10, X9);
    a.bcond(LE, have);
    a.bind(failInc);
    a.mov(X0, X19);
    a.movAbs(X1, d.msgIncompleteUnicode);
    a.addi(X1, X1, 8);
    a.bl("h_rt_json__fail");
    a.movz(X0, 0);
    a.movz(X1, 0);
    restoreRegs(a, {X19, X20, X21, X22});
    a.ret();
    a.bind(have);
    a.movz(X21, 0);  // v
    a.movz(X22, 0);  // k
    a.bind(loop);
    a.cmpi(X22, 4);
    a.bcond(GE, done);
    a.ldr(X10, X19, 0);  // s
    a.add(X10, X10, X20);
    a.ldrb(X11, X10, 0);  // c
    a.addi(X20, X20, 1);  // pos++
    a.movz(X12, 4);
    a.lslv(X21, X21, X12);  // v <<= 4
    a.subi(X13, X11, 48);
    a.cmpi(X13, 9);
    a.bcond(LS, got);
    a.subi(X13, X11, 97);
    a.cmpi(X13, 5);
    a.bcond(LS, lower);
    a.subi(X13, X11, 65);
    a.cmpi(X13, 5);
    a.bcond(HI, invalid);
    a.addi(X13, X13, 10);
    a.b(got);
    a.bind(lower);
    a.addi(X13, X13, 10);
    a.bind(got);
    a.orr(X21, X21, X13);
    a.addi(X22, X22, 1);
    a.b(loop);
    a.bind(invalid);
    a.str(X20, X19, 16);  // pos already advanced past the bad byte
    a.mov(X0, X19);
    a.movAbs(X1, d.msgInvalidHex);
    a.addi(X1, X1, 8);
    a.bl("h_rt_json__fail");
    a.movz(X0, 0);
    a.movz(X1, 0);
    restoreRegs(a, {X19, X20, X21, X22});
    a.ret();
    a.bind(done);
    a.str(X20, X19, 16);
    a.movz(X0, 1);
    a.mov(X1, X21);
    restoreRegs(a, {X19, X20, X21, X22});
    a.ret();
}

// h_rt_json__append_utf8(x0 = codepoint, x1 = dst) -> x0 = updated dst
// Mirrors json_append_utf8.  Leaf: clobbers x9, x10.
void emitAppendUtf8(Asm& a) {
    a.bind("h_rt_json__append_utf8");
    std::string l2 = a.newLabel("ju2");
    std::string l3 = a.newLabel("ju3");
    std::string l4 = a.newLabel("ju4");
    auto emitTailByte = [&](int shift, int prefix, bool mask) {
        if (shift == 0) {
            a.mov(X10, X0);
        } else {
            a.movz(X9, static_cast<uint16_t>(shift));
            a.lsrv(X10, X0, X9);
        }
        if (mask) {
            a.movz(X9, 0x3F);
            a.and_(X10, X10, X9);
        }
        a.movz(X9, static_cast<uint16_t>(prefix));
        a.orr(X10, X10, X9);
        a.strb(X10, X1, 0);
        a.addi(X1, X1, 1);
    };
    // cp <= 0x7F
    a.cmpi(X0, 0x7F);
    a.bcond(HI, l2);
    a.strb(X0, X1, 0);
    a.addi(X0, X1, 1);
    a.ret();
    // 0x80..0x7FF: 2 bytes
    a.bind(l2);
    a.cmpi(X0, 0x7FF);
    a.bcond(HI, l3);
    emitTailByte(6, 0xC0, false);
    emitTailByte(0, 0x80, true);
    a.mov(X0, X1);
    a.ret();
    // 0x800..0xFFFF: 3 bytes (0xFFFF does not fit cmpi's 12-bit immediate)
    a.bind(l3);
    a.movImm(X9, 0xFFFF);
    a.cmp(X0, X9);
    a.bcond(HI, l4);
    emitTailByte(12, 0xE0, false);
    emitTailByte(6, 0x80, true);
    emitTailByte(0, 0x80, true);
    a.mov(X0, X1);
    a.ret();
    // > 0xFFFF: 4 bytes
    a.bind(l4);
    emitTailByte(18, 0xF0, false);
    emitTailByte(12, 0x80, true);
    emitTailByte(6, 0x80, true);
    emitTailByte(0, 0x80, true);
    a.mov(X0, X1);
    a.ret();
}

// h_rt_json__parse_string(x0 = ctx) -> x0 = String ptr, or 0 on error.
// Mirrors JsonParser::parseString exactly (called when the next byte is '"',
// or to report "expected string").
void emitParseString(Asm& a, const JsonData& d) {
    a.bind("h_rt_json__parse_string");
    saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    // X19 = ctx, X20 = s, X21 = len, X22 = pos, X23 = base (bytes at base+8),
    // X24 = dst write pointer, X25 = c / codepoint, X26..X28 = temps.
    a.mov(X19, X0);
    a.ldr(X20, X19, 0);
    a.ldr(X21, X19, 8);
    a.ldr(X22, X19, 16);

    const std::string loop = a.newLabel("jps_loop");
    const std::string done = a.newLabel("jps_done");
    const std::string retFail = a.newLabel("jps_retfail");
    const std::string failExpected = a.newLabel("jps_expected");
    const std::string failUnterm = a.newLabel("jps_unterm");
    const std::string failCtrl = a.newLabel("jps_ctrl");
    const std::string failUntermEsc = a.newLabel("jps_untermesc");
    const std::string failInvalidEsc = a.newLabel("jps_invalidesc");
    const std::string failUnpairedHigh = a.newLabel("jps_unpairedhigh");
    const std::string failInvalidLow = a.newLabel("jps_invalidlow");
    const std::string failUnpairedLow = a.newLabel("jps_unpairedlow");
    const std::string esc = a.newLabel("jps_esc");
    const std::string escSame = a.newLabel("jps_escsame");
    const std::string escB = a.newLabel("jps_escb");
    const std::string escF = a.newLabel("jps_escf");
    const std::string escN = a.newLabel("jps_escn");
    const std::string escR = a.newLabel("jps_escr");
    const std::string escT = a.newLabel("jps_esct");
    const std::string escU = a.newLabel("jps_escu");
    const std::string checkLow = a.newLabel("jps_checklow");
    const std::string appendCp = a.newLabel("jps_appendcp");

    auto failTo = [&](const std::string& msgLabel, const std::string& target) {
        a.str(X22, X19, 16);
        emitFailTo(a, d, X19, msgLabel, target);
    };

    // Must start with '"'.
    a.cmp(X22, X21);
    a.bcond(GE, failExpected);
    a.add(X9, X20, X22);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 34);
    a.bcond(NE, failExpected);
    a.addi(X22, X22, 1);

    // Output never exceeds the remaining input length: allocate maxOut + 8.
    a.sub(X0, X21, X22);
    a.addi(X0, X0, 8);
    a.bl("h_rt_alloc");
    a.mov(X23, X0);
    a.addi(X24, X23, 8);

    a.bind(loop);
    a.cmp(X22, X21);
    a.bcond(GE, failUnterm);
    a.add(X9, X20, X22);
    a.ldrb(X25, X9, 0);
    a.addi(X22, X22, 1);
    a.cmpi(X25, 34);
    a.bcond(EQ, done);
    a.cmpi(X25, 0x20);
    a.bcond(LT, failCtrl);
    a.cmpi(X25, 92);
    a.bcond(EQ, esc);
    // Plain byte.
    a.strb(X25, X24, 0);
    a.addi(X24, X24, 1);
    a.b(loop);

    // Escape sequence.
    a.bind(esc);
    a.cmp(X22, X21);
    a.bcond(GE, failUntermEsc);
    a.add(X9, X20, X22);
    a.ldrb(X25, X9, 0);
    a.addi(X22, X22, 1);
    a.cmpi(X25, 34);
    a.bcond(EQ, escSame);  // \"
    a.cmpi(X25, 92);
    a.bcond(EQ, escSame);  // escaped backslash
    a.cmpi(X25, 47);
    a.bcond(EQ, escSame);  // \/
    a.cmpi(X25, 98);
    a.bcond(EQ, escB);  // \b
    a.cmpi(X25, 102);
    a.bcond(EQ, escF);  // \f
    a.cmpi(X25, 110);
    a.bcond(EQ, escN);  // \n
    a.cmpi(X25, 114);
    a.bcond(EQ, escR);  // \r
    a.cmpi(X25, 116);
    a.bcond(EQ, escT);  // \t
    a.cmpi(X25, 117);
    a.bcond(EQ, escU);  // \u
    a.b(failInvalidEsc);
    a.bind(escSame);
    a.strb(X25, X24, 0);
    a.addi(X24, X24, 1);
    a.b(loop);
    a.bind(escB);
    a.movz(X25, 8);
    a.b(escSame);
    a.bind(escF);
    a.movz(X25, 12);
    a.b(escSame);
    a.bind(escN);
    a.movz(X25, 10);
    a.b(escSame);
    a.bind(escR);
    a.movz(X25, 13);
    a.b(escSame);
    a.bind(escT);
    a.movz(X25, 9);
    a.b(escSame);

    // \uXXXX with surrogate pair handling.
    a.bind(escU);
    a.str(X22, X19, 16);
    a.mov(X0, X19);
    a.bl("h_rt_json__readhex4");  // x0 = ok, x1 = cp
    a.ldr(X22, X19, 16);
    a.cbz(X0, retFail);
    a.mov(X25, X1);  // cp
    // High surrogate 0xD800..0xDBFF?
    a.movImm(X9, 0xD800);
    a.cmp(X25, X9);
    a.bcond(LT, checkLow);
    a.movImm(X9, 0xDBFF);
    a.cmp(X25, X9);
    a.bcond(GT, checkLow);
    // Need a "\uXXXX" low surrogate starting at pos.
    a.addi(X9, X22, 1);
    a.cmp(X9, X21);
    a.bcond(GE, failUnpairedHigh);  // pos + 1 >= len
    a.add(X9, X20, X22);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 92);
    a.bcond(NE, failUnpairedHigh);
    a.ldrb(X10, X9, 1);
    a.cmpi(X10, 117);
    a.bcond(NE, failUnpairedHigh);
    a.addi(X22, X22, 2);
    a.str(X22, X19, 16);
    a.mov(X0, X19);
    a.bl("h_rt_json__readhex4");  // low surrogate
    a.ldr(X22, X19, 16);
    a.cbz(X0, retFail);
    a.mov(X26, X1);  // lo
    a.movImm(X9, 0xDC00);
    a.cmp(X26, X9);
    a.bcond(LT, failInvalidLow);
    a.movImm(X9, 0xDFFF);
    a.cmp(X26, X9);
    a.bcond(GT, failInvalidLow);
    // cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00)
    a.movImm(X9, 0xD800);
    a.sub(X25, X25, X9);
    a.movz(X9, 10);
    a.lslv(X25, X25, X9);
    a.movImm(X9, 0xDC00);
    a.sub(X26, X26, X9);
    a.add(X25, X25, X26);
    a.movImm(X9, 0x10000);
    a.add(X25, X25, X9);
    a.b(appendCp);
    // Lone low surrogate?
    a.bind(checkLow);
    a.movImm(X9, 0xDC00);
    a.cmp(X25, X9);
    a.bcond(LT, appendCp);
    a.movImm(X9, 0xDFFF);
    a.cmp(X25, X9);
    a.bcond(GT, appendCp);
    a.b(failUnpairedLow);
    // Encode UTF-8.
    a.bind(appendCp);
    a.mov(X0, X25);
    a.mov(X1, X24);
    a.bl("h_rt_json__append_utf8");  // x0 = updated dst
    a.mov(X24, X0);
    a.b(loop);

    // Failure paths.
    a.bind(failExpected);
    failTo(d.msgExpectedString, retFail);
    a.bind(failUnterm);
    failTo(d.msgUnterminatedString, retFail);
    a.bind(failCtrl);
    failTo(d.msgUnescapedControl, retFail);
    a.bind(failUntermEsc);
    failTo(d.msgUnterminatedEscape, retFail);
    a.bind(failInvalidEsc);
    failTo(d.msgInvalidEscape, retFail);
    a.bind(failUnpairedHigh);
    failTo(d.msgUnpairedHigh, retFail);
    a.bind(failInvalidLow);
    failTo(d.msgInvalidLow, retFail);
    a.bind(failUnpairedLow);
    failTo(d.msgUnpairedLow, retFail);

    a.bind(retFail);
    a.movz(X0, 0);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();

    a.bind(done);
    // outLen = dst - (base + 8); store length header at base[0].
    a.str(X22, X19, 16);  // write the consumed position back to ctx
    a.sub(X9, X24, X23);
    a.subi(X9, X9, 8);
    a.str(X9, X23, 0);
    a.addi(X0, X23, 8);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();
}

// h_rt_json__parse_number(x0 = ctx) -> x0 = Json node, or 0 on error.
void emitParseNumber(Asm& a, const JsonData& d) {
    a.bind("h_rt_json__parse_number");
    saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    // X19 = ctx, X20 = s, X21 = len, X22 = pos, X23 = start, X24 = isFloat,
    // X25 = token String / node, X26 = Option / temp, X27, X28 = temps.
    a.mov(X19, X0);
    a.ldr(X20, X19, 0);
    a.ldr(X21, X19, 8);
    a.ldr(X22, X19, 16);
    a.mov(X23, X22);
    a.movz(X24, 0);

    const std::string failInvalid = a.newLabel("jpn_invalid");
    const std::string failLeadingZero = a.newLabel("jpn_leadingzero");
    const std::string failFraction = a.newLabel("jpn_fraction");
    const std::string failExponent = a.newLabel("jpn_exponent");
    const std::string failRange = a.newLabel("jpn_range");
    const std::string retFail = a.newLabel("jpn_retfail");
    const std::string retNode = a.newLabel("jpn_retnode");
    const std::string afterMinus = a.newLabel("jpn_afterminus");
    const std::string nonzero = a.newLabel("jpn_nonzero");
    const std::string digLoop = a.newLabel("jpn_digloop");
    const std::string afterInt = a.newLabel("jpn_afterint");
    const std::string fracLoop = a.newLabel("jpn_fracloop");
    const std::string checkExp = a.newLabel("jpn_checkexp");
    const std::string expStart = a.newLabel("jpn_expstart");
    const std::string expSign = a.newLabel("jpn_expsign");
    const std::string expDigits = a.newLabel("jpn_expdigits");
    const std::string expLoop = a.newLabel("jpn_exploop");
    const std::string numberDone = a.newLabel("jpn_numberdone");
    const std::string tryFloat = a.newLabel("jpn_tryfloat");

    // Optional '-'.
    a.cmp(X22, X21);
    a.bcond(GE, afterMinus);
    a.add(X9, X20, X22);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 45);
    a.bcond(NE, afterMinus);
    a.addi(X22, X22, 1);
    a.bind(afterMinus);
    // Integer part: at least one digit.
    a.cmp(X22, X21);
    a.bcond(GE, failInvalid);
    a.add(X9, X20, X22);
    a.ldrb(X10, X9, 0);
    a.subi(X11, X10, 48);
    a.cmpi(X11, 9);
    a.bcond(HI, failInvalid);
    a.cmpi(X10, 48);
    a.bcond(NE, nonzero);
    // Leading zero: consume it, then reject an immediately following digit.
    a.addi(X22, X22, 1);
    a.cmp(X22, X21);
    a.bcond(GE, afterInt);
    a.add(X9, X20, X22);
    a.ldrb(X10, X9, 0);
    a.subi(X11, X10, 48);
    a.cmpi(X11, 9);
    a.bcond(LS, failLeadingZero);
    a.b(afterInt);
    a.bind(nonzero);
    a.bind(digLoop);
    a.cmp(X22, X21);
    a.bcond(GE, afterInt);
    a.add(X9, X20, X22);
    a.ldrb(X10, X9, 0);
    a.subi(X11, X10, 48);
    a.cmpi(X11, 9);
    a.bcond(HI, afterInt);
    a.addi(X22, X22, 1);
    a.b(digLoop);
    a.bind(afterInt);
    // Optional fraction.
    a.cmp(X22, X21);
    a.bcond(GE, checkExp);
    a.add(X9, X20, X22);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 46);
    a.bcond(NE, checkExp);
    a.movz(X24, 1);
    a.addi(X22, X22, 1);
    a.cmp(X22, X21);
    a.bcond(GE, failFraction);
    a.add(X9, X20, X22);
    a.ldrb(X10, X9, 0);
    a.subi(X11, X10, 48);
    a.cmpi(X11, 9);
    a.bcond(HI, failFraction);
    a.bind(fracLoop);
    a.cmp(X22, X21);
    a.bcond(GE, checkExp);
    a.add(X9, X20, X22);
    a.ldrb(X10, X9, 0);
    a.subi(X11, X10, 48);
    a.cmpi(X11, 9);
    a.bcond(HI, checkExp);
    a.addi(X22, X22, 1);
    a.b(fracLoop);
    a.bind(checkExp);
    // Optional exponent.
    a.cmp(X22, X21);
    a.bcond(GE, numberDone);
    a.add(X9, X20, X22);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 101);
    a.bcond(EQ, expStart);  // 'e'
    a.cmpi(X10, 69);
    a.bcond(NE, numberDone);  // 'E'
    a.bind(expStart);
    a.movz(X24, 1);
    a.addi(X22, X22, 1);
    a.cmp(X22, X21);
    a.bcond(GE, failExponent);
    a.add(X9, X20, X22);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 43);
    a.bcond(EQ, expSign);
    a.cmpi(X10, 45);
    a.bcond(NE, expDigits);
    a.bind(expSign);
    a.addi(X22, X22, 1);
    a.bind(expDigits);
    a.cmp(X22, X21);
    a.bcond(GE, failExponent);
    a.add(X9, X20, X22);
    a.ldrb(X10, X9, 0);
    a.subi(X11, X10, 48);
    a.cmpi(X11, 9);
    a.bcond(HI, failExponent);
    a.bind(expLoop);
    a.cmp(X22, X21);
    a.bcond(GE, numberDone);
    a.add(X9, X20, X22);
    a.ldrb(X10, X9, 0);
    a.subi(X11, X10, 48);
    a.cmpi(X11, 9);
    a.bcond(HI, numberDone);
    a.addi(X22, X22, 1);
    a.b(expLoop);

    a.bind(numberDone);
    a.str(X22, X19, 16);
    // token = s[start..pos)
    a.sub(X1, X22, X23);
    a.add(X0, X20, X23);
    a.bl("h_rt_str_from_buf");
    a.mov(X25, X0);
    // Integers first (no '.'/'e'/'E'); fall back to Float on overflow.
    a.cbnz(X24, tryFloat);
    a.mov(X0, X25);
    a.bl("h_rt_str_parse_int");
    a.mov(X26, X0);
    a.ldr(X9, X26, 0);
    a.cbnz(X9, tryFloat);
    a.ldr(X27, X26, 8);
    a.movz(X0, 2);
    a.mov(X1, X27);
    a.bl("h_rt_json__alloc_node");
    a.b(retNode);
    a.bind(tryFloat);
    a.mov(X0, X25);
    a.bl("h_rt_str_parse_float");
    a.mov(X26, X0);
    a.ldr(X9, X26, 0);
    a.cbnz(X9, failRange);
    a.ldr(X27, X26, 8);
    a.movz(X0, 3);
    a.mov(X1, X27);
    a.bl("h_rt_json__alloc_node");
    a.b(retNode);

    a.bind(failInvalid);
    a.str(X22, X19, 16);
    emitFailTo(a, d, X19, d.msgInvalidNumber, retFail);
    a.bind(failLeadingZero);
    a.str(X22, X19, 16);
    emitFailTo(a, d, X19, d.msgLeadingZero, retFail);
    a.bind(failFraction);
    a.str(X22, X19, 16);
    emitFailTo(a, d, X19, d.msgInvalidFraction, retFail);
    a.bind(failExponent);
    a.str(X22, X19, 16);
    emitFailTo(a, d, X19, d.msgInvalidExponent, retFail);
    a.bind(failRange);
    emitFailTo(a, d, X19, d.msgNumberOutOfRange, retFail);

    a.bind(retFail);
    a.movz(X0, 0);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();
    a.bind(retNode);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();
}

// h_rt_json__fail_unexpected(x0 = ctx, x1 = byte c) -> x0 = 0
// Fails with `unexpected character 'c'` at the current ctx->pos.
void emitFailUnexpected(Asm& a, const JsonData& d) {
    a.bind("h_rt_json__fail_unexpected");
    saveRegs(a, {X19, X20, X21});
    a.mov(X19, X0);  // ctx
    a.mov(X20, X1);  // byte
    a.movz(X0, 32);
    a.bl("h_rt_alloc");
    a.mov(X21, X0);  // base: len at [base], bytes at base+8
    // Copy the 22-byte prefix "unexpected character '".
    a.movAbs(X9, d.unexpectedPrefix);
    a.addi(X9, X9, 8);
    a.addi(X10, X21, 8);
    a.movz(X11, 0);
    std::string loop = a.newLabel("jfu_loop");
    std::string done = a.newLabel("jfu_done");
    a.bind(loop);
    a.cmpi(X11, 22);
    a.bcond(GE, done);
    a.add(X12, X9, X11);
    a.ldrb(X13, X12, 0);
    a.add(X14, X10, X11);
    a.strb(X13, X14, 0);
    a.addi(X11, X11, 1);
    a.b(loop);
    a.bind(done);
    a.strb(X20, X21, 30);  // base + 8 + 22
    a.movz(X9, 39);        // '\''
    a.strb(X9, X21, 31);
    a.movz(X9, 24);
    a.str(X9, X21, 0);
    a.mov(X0, X19);
    a.addi(X1, X21, 8);
    a.bl("h_rt_json__fail");
    a.movz(X0, 0);
    restoreRegs(a, {X19, X20, X21});
    a.ret();
}

// h_rt_json__parse_value(x0 = ctx, x1 = depth) -> x0 = Json node, or 0.
void emitParseValue(Asm& a, const JsonData& d) {
    a.bind("h_rt_json__parse_value");
    saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    // X19 = ctx, X20 = depth, X21 = node/array/map, X22 = s, X23 = len,
    // X24 = pos, X25 = c, X26..X28 = temps.
    a.mov(X19, X0);
    a.mov(X20, X1);

    const std::string retZero = a.newLabel("jpv_retzero");
    const std::string retNode = a.newLabel("jpv_retnode");
    const std::string depthOk = a.newLabel("jpv_depthok");
    const std::string haveChar = a.newLabel("jpv_havechar");
    const std::string parseStr = a.newLabel("jpv_str");
    const std::string parseArr = a.newLabel("jpv_arr");
    const std::string parseObj = a.newLabel("jpv_obj");
    const std::string parseNum = a.newLabel("jpv_num");
    const std::string litNull = a.newLabel("jpv_null");
    const std::string litTrue = a.newLabel("jpv_true");
    const std::string litFalse = a.newLabel("jpv_false");
    const std::string failLiteral = a.newLabel("jpv_faillit");
    const std::string failEnd = a.newLabel("jpv_failend");
    const std::string failDeep = a.newLabel("jpv_faildeep");
    const std::string failUnexpected = a.newLabel("jpv_failunexpected");

    // Depth check happens before skipWs, matching JsonParser::parseValue.
    a.cmpi(X20, 512);
    a.bcond(GT, failDeep);
    a.bind(depthOk);
    a.mov(X0, X19);
    a.bl("h_rt_json__skipws");
    a.ldr(X22, X19, 0);
    a.ldr(X23, X19, 8);
    a.ldr(X24, X19, 16);
    a.cmp(X24, X23);
    a.bcond(LT, haveChar);
    a.b(failEnd);
    a.bind(haveChar);
    a.add(X9, X22, X24);
    a.ldrb(X25, X9, 0);
    a.cmpi(X25, 110);
    a.bcond(EQ, litNull);  // 'n'
    a.cmpi(X25, 116);
    a.bcond(EQ, litTrue);  // 't'
    a.cmpi(X25, 102);
    a.bcond(EQ, litFalse);  // 'f'
    a.cmpi(X25, 34);
    a.bcond(EQ, parseStr);  // '"'
    a.cmpi(X25, 91);
    a.bcond(EQ, parseArr);  // '['
    a.cmpi(X25, 123);
    a.bcond(EQ, parseObj);  // '{'
    a.cmpi(X25, 45);
    a.bcond(EQ, parseNum);  // '-'
    a.subi(X9, X25, 48);
    a.cmpi(X9, 9);
    a.bcond(LS, parseNum);
    a.b(failUnexpected);

    // ---- literals -----------------------------------------------------
    auto emitLiteral = [&](const std::string& litLbl, int litLen, int tag, int payload) {
        a.mov(X0, X22);
        a.mov(X1, X24);
        a.mov(X2, X23);
        a.movAbs(X3, litLbl);
        a.addi(X3, X3, 8);
        a.bl("h_rt_json__match_lit");
        a.cbz(X0, failLiteral);
        a.addi(X24, X24, static_cast<uint32_t>(litLen));
        a.str(X24, X19, 16);
        a.movz(X0, static_cast<uint16_t>(tag));
        a.movz(X1, static_cast<uint16_t>(payload));
        a.bl("h_rt_json__alloc_node");
        a.b(retNode);
    };
    a.bind(litNull);
    emitLiteral(d.litNull, 4, 0, 0);
    a.bind(litTrue);
    emitLiteral(d.litTrue, 4, 1, 1);
    a.bind(litFalse);
    emitLiteral(d.litFalse, 5, 1, 0);

    // ---- string -------------------------------------------------------
    a.bind(parseStr);
    a.mov(X0, X19);
    a.bl("h_rt_json__parse_string");
    a.mov(X21, X0);
    a.cbz(X21, retZero);
    a.movz(X0, 4);
    a.mov(X1, X21);
    a.bl("h_rt_json__alloc_node");
    a.b(retNode);

    // ---- number -------------------------------------------------------
    a.bind(parseNum);
    a.mov(X0, X19);
    a.bl("h_rt_json__parse_number");
    a.b(retNode);

    // ---- array --------------------------------------------------------
    a.bind(parseArr);
    a.addi(X24, X24, 1);
    a.str(X24, X19, 16);
    a.mov(X0, X19);
    a.bl("h_rt_json__skipws");
    a.ldr(X22, X19, 0);
    a.ldr(X23, X19, 8);
    a.ldr(X24, X19, 16);
    const std::string arrNonEmpty = a.newLabel("jpv_arrne");
    const std::string arrLoop = a.newLabel("jpv_arrloop");
    const std::string arrComma = a.newLabel("jpv_arrcomma");
    const std::string arrClose = a.newLabel("jpv_arrclose");
    const std::string arrUnterminated = a.newLabel("jpv_arrunterm");
    const std::string arrExpect = a.newLabel("jpv_arrexpect");
    a.cmp(X24, X23);
    a.bcond(GE, arrNonEmpty);
    a.add(X9, X22, X24);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 93);  // ']'
    a.bcond(NE, arrNonEmpty);
    // Empty array.
    a.addi(X24, X24, 1);
    a.str(X24, X19, 16);
    a.movz(X0, 0);
    a.bl("h_rt_arr_new");
    a.mov(X21, X0);
    a.movz(X0, 5);
    a.mov(X1, X21);
    a.bl("h_rt_json__alloc_node");
    a.b(retNode);
    a.bind(arrNonEmpty);
    a.movz(X0, 0);
    a.bl("h_rt_arr_new");
    a.mov(X21, X0);
    a.bind(arrLoop);
    a.mov(X0, X19);
    a.addi(X1, X20, 1);
    a.bl("h_rt_json__parse_value");
    a.cbz(X0, retZero);
    a.mov(X1, X0);
    a.mov(X0, X21);
    a.bl("h_rt_arr_push");
    a.mov(X21, X0);
    a.mov(X0, X19);
    a.bl("h_rt_json__skipws");
    a.ldr(X22, X19, 0);
    a.ldr(X23, X19, 8);
    a.ldr(X24, X19, 16);
    a.cmp(X24, X23);
    a.bcond(GE, arrUnterminated);
    a.add(X9, X22, X24);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 44);  // ','
    a.bcond(EQ, arrComma);
    a.cmpi(X10, 93);  // ']'
    a.bcond(EQ, arrClose);
    a.b(arrExpect);
    a.bind(arrComma);
    a.addi(X24, X24, 1);
    a.str(X24, X19, 16);
    a.b(arrLoop);
    a.bind(arrClose);
    a.addi(X24, X24, 1);
    a.str(X24, X19, 16);
    a.b(arrExpect + "_done");
    a.bind(arrUnterminated);
    emitFailTo(a, d, X19, d.msgUnterminatedArray, retZero);
    a.bind(arrExpect);
    emitFailTo(a, d, X19, d.msgExpectedCommaBracket, retZero);
    a.bind(arrExpect + "_done");
    a.movz(X0, 5);
    a.mov(X1, X21);
    a.bl("h_rt_json__alloc_node");
    a.b(retNode);

    // ---- object -------------------------------------------------------
    a.bind(parseObj);
    a.addi(X24, X24, 1);
    a.str(X24, X19, 16);
    a.mov(X0, X19);
    a.bl("h_rt_json__skipws");
    a.ldr(X22, X19, 0);
    a.ldr(X23, X19, 8);
    a.ldr(X24, X19, 16);
    const std::string objNonEmpty = a.newLabel("jpv_objne");
    const std::string objLoop = a.newLabel("jpv_objloop");
    const std::string objComma = a.newLabel("jpv_objcomma");
    const std::string objClose = a.newLabel("jpv_objclose");
    const std::string objUnterminated = a.newLabel("jpv_objunterm");
    const std::string objExpectedKey = a.newLabel("jpv_objexpkey");
    const std::string objExpectedColon = a.newLabel("jpv_objexpcolon");
    const std::string objExpectedSep = a.newLabel("jpv_objexpsep");
    const std::string objDone = a.newLabel("jpv_objdone");
    a.cmp(X24, X23);
    a.bcond(GE, objNonEmpty);
    a.add(X9, X22, X24);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 125);  // '}'
    a.bcond(NE, objNonEmpty);
    // Empty object.
    a.addi(X24, X24, 1);
    a.str(X24, X19, 16);
    a.movz(X0, 0);
    a.bl("h_rt_map_new");
    a.mov(X21, X0);
    a.movz(X0, 6);
    a.mov(X1, X21);
    a.bl("h_rt_json__alloc_node");
    a.b(retNode);
    a.bind(objNonEmpty);
    a.movz(X0, 0);
    a.bl("h_rt_map_new");
    a.mov(X21, X0);
    a.bind(objLoop);
    a.mov(X0, X19);
    a.bl("h_rt_json__skipws");
    a.ldr(X22, X19, 0);
    a.ldr(X23, X19, 8);
    a.ldr(X24, X19, 16);
    a.cmp(X24, X23);
    a.bcond(GE, objExpectedKey);
    a.add(X9, X22, X24);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 34);  // '"'
    a.bcond(NE, objExpectedKey);
    a.mov(X0, X19);
    a.bl("h_rt_json__parse_string");
    a.mov(X25, X0);  // key
    a.cbz(X25, retZero);
    a.mov(X0, X19);
    a.bl("h_rt_json__skipws");
    a.ldr(X22, X19, 0);
    a.ldr(X23, X19, 8);
    a.ldr(X24, X19, 16);
    a.cmp(X24, X23);
    a.bcond(GE, objExpectedColon);
    a.add(X9, X22, X24);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 58);  // ':'
    a.bcond(NE, objExpectedColon);
    a.addi(X24, X24, 1);
    a.str(X24, X19, 16);
    a.mov(X0, X19);
    a.addi(X1, X20, 1);
    a.bl("h_rt_json__parse_value");
    a.mov(X26, X0);  // value
    a.cbz(X26, retZero);
    a.mov(X0, X21);
    a.mov(X1, X25);
    a.mov(X2, X26);
    a.movAbs(X3, "h_rt_str_eq");
    a.bl("h_rt_map_set");
    a.mov(X0, X19);
    a.bl("h_rt_json__skipws");
    a.ldr(X22, X19, 0);
    a.ldr(X23, X19, 8);
    a.ldr(X24, X19, 16);
    a.cmp(X24, X23);
    a.bcond(GE, objUnterminated);
    a.add(X9, X22, X24);
    a.ldrb(X10, X9, 0);
    a.cmpi(X10, 44);  // ','
    a.bcond(EQ, objComma);
    a.cmpi(X10, 125);  // '}'
    a.bcond(EQ, objClose);
    a.b(objExpectedSep);
    a.bind(objComma);
    a.addi(X24, X24, 1);
    a.str(X24, X19, 16);
    a.b(objLoop);
    a.bind(objClose);
    a.addi(X24, X24, 1);
    a.str(X24, X19, 16);
    a.b(objDone);
    a.bind(objUnterminated);
    emitFailTo(a, d, X19, d.msgUnterminatedObject, retZero);
    a.bind(objExpectedKey);
    emitFailTo(a, d, X19, d.msgExpectedObjKey, retZero);
    a.bind(objExpectedColon);
    emitFailTo(a, d, X19, d.msgExpectedColon, retZero);
    a.bind(objExpectedSep);
    emitFailTo(a, d, X19, d.msgExpectedCommaBrace, retZero);
    a.bind(objDone);
    a.movz(X0, 6);
    a.mov(X1, X21);
    a.bl("h_rt_json__alloc_node");
    a.b(retNode);

    // ---- failure paths ------------------------------------------------
    a.bind(failLiteral);
    emitFailTo(a, d, X19, d.msgInvalidLiteral, retZero);
    a.bind(failEnd);
    emitFailTo(a, d, X19, d.msgUnexpectedEnd, retZero);
    a.bind(failDeep);
    emitFailTo(a, d, X19, d.msgNestingTooDeep, retZero);
    a.bind(failUnexpected);
    a.mov(X0, X19);
    a.mov(X1, X25);
    a.bl("h_rt_json__fail_unexpected");
    a.b(retZero);

    a.bind(retZero);
    a.movz(X0, 0);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();
    a.bind(retNode);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();
}

// h_rt_json_parse(x0 = input String) -> x0 = Result<Json,String>
void emitParse(Asm& a, const JsonData& d) {
    a.bind("h_rt_json_parse");
    saveRegs(a, {X19, X20, X21});
    a.mov(X19, X0);  // input
    a.movz(X0, 32);
    a.bl("h_rt_alloc");
    a.mov(X20, X0);  // ctx: [0]=s, [8]=len, [16]=pos, [24]=err
    a.str(X19, X20, 0);
    a.ldur(X9, X19, -8);
    a.str(X9, X20, 8);
    a.movz(X9, 0);
    a.str(X9, X20, 16);
    a.str(X9, X20, 24);
    // Parse the root value at depth 0.
    a.mov(X0, X20);
    a.movz(X1, 0);
    a.bl("h_rt_json__parse_value");
    a.mov(X21, X0);
    const std::string parsedOk = a.newLabel("jparse_ok");
    const std::string trailing = a.newLabel("jparse_trailing");
    const std::string okDone = a.newLabel("jparse_okdone");
    a.cbnz(X21, parsedOk);
    // Failure: Err(ctx->err).
    a.ldr(X1, X20, 24);
    a.movz(X0, 1);
    a.bl("h_rt_json__alloc_node");
    restoreRegs(a, {X19, X20, X21});
    a.ret();
    a.bind(parsedOk);
    a.mov(X0, X20);
    a.bl("h_rt_json__skipws");
    a.ldr(X9, X20, 16);
    a.ldr(X10, X20, 8);
    a.cmp(X9, X10);
    a.bcond(NE, trailing);
    // Ok(node).
    a.movz(X0, 0);
    a.mov(X1, X21);
    a.bl("h_rt_json__alloc_node");
    restoreRegs(a, {X19, X20, X21});
    a.ret();
    a.bind(trailing);
    a.mov(X0, X20);
    a.movAbs(X1, d.msgTrailing);
    a.addi(X1, X1, 8);
    a.bl("h_rt_json__fail");
    a.ldr(X1, X20, 24);
    a.movz(X0, 1);
    a.bl("h_rt_json__alloc_node");
    restoreRegs(a, {X19, X20, X21});
    a.ret();
    a.bind(okDone);
    restoreRegs(a, {X19, X20, X21});
    a.ret();
}

// ---------------------------------------------------------------------------
// Float formatting
// ---------------------------------------------------------------------------

// h_rt_json__format_double(x0 = double bits) -> x0 = String
// Non-finite -> "null"; otherwise h_rt_float_to_str(bits), appending ".0"
// when the result has none of '.', 'e', 'E'.
void emitFormatDouble(Asm& a, const JsonData& d) {
    a.bind("h_rt_json__format_double");
    saveRegs(a, {X19, X20, X21});
    a.mov(X19, X0);
    a.movImm(X9, 0x7FF0000000000000ULL);
    a.and_(X10, X19, X9);
    a.cmp(X10, X9);
    const std::string finite = a.newLabel("jfd_finite");
    const std::string hasDot = a.newLabel("jfd_hasdot");
    const std::string append = a.newLabel("jfd_append");
    const std::string scan = a.newLabel("jfd_scan");
    a.bcond(NE, finite);
    a.movAbs(X0, d.litNull);
    a.addi(X0, X0, 8);
    restoreRegs(a, {X19, X20, X21});
    a.ret();
    a.bind(finite);
    a.mov(X0, X19);
    a.bl("h_rt_float_to_str");
    a.mov(X20, X0);
    a.ldur(X21, X20, -8);  // len
    a.movz(X9, 0);         // i
    a.bind(scan);
    a.cmp(X9, X21);
    a.bcond(GE, append);
    a.add(X10, X20, X9);
    a.ldrb(X11, X10, 0);
    a.cmpi(X11, 46);  // '.'
    a.bcond(EQ, hasDot);
    a.cmpi(X11, 101);  // 'e'
    a.bcond(EQ, hasDot);
    a.cmpi(X11, 69);  // 'E'
    a.bcond(EQ, hasDot);
    a.addi(X9, X9, 1);
    a.b(scan);
    a.bind(hasDot);
    a.mov(X0, X20);
    restoreRegs(a, {X19, X20, X21});
    a.ret();
    a.bind(append);
    a.mov(X0, X20);
    a.movAbs(X1, d.dotZero);
    a.addi(X1, X1, 8);
    a.bl("h_rt_str_concat");
    restoreRegs(a, {X19, X20, X21});
    a.ret();
}

// ---------------------------------------------------------------------------
// Writer (stringify) internals
// ---------------------------------------------------------------------------

// h_rt_json__w_ensure(x0 = wctx, x1 = extra): grow buffer so len+extra fits.
// wctx: [0]=buf, [8]=len, [16]=cap, [24]=reserved.
void emitWEnsure(Asm& a) {
    a.bind("h_rt_json__w_ensure");
    saveRegs(a, {X19, X20, X21});
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.ldr(X21, X19, 8);
    a.add(X21, X21, X20);  // needed = len + extra
    a.ldr(X9, X19, 16);    // cap
    const std::string done = a.newLabel("jwe_done");
    const std::string loop = a.newLabel("jwe_loop");
    const std::string zero = a.newLabel("jwe_zero");
    const std::string grow = a.newLabel("jwe_grow");
    a.cmp(X21, X9);
    a.bcond(LE, done);
    a.cbz(X9, zero);
    a.bind(loop);
    a.cmp(X21, X9);
    a.bcond(LE, grow);
    a.add(X9, X9, X9);
    a.b(loop);
    a.bind(zero);
    a.movz(X9, 64);
    a.b(loop);
    a.bind(grow);
    a.mov(X21, X9);  // new cap
    a.ldr(X0, X19, 0);
    a.mov(X1, X21);
    a.bl("h_rt_realloc");
    a.str(X0, X19, 0);
    a.str(X21, X19, 16);
    a.bind(done);
    restoreRegs(a, {X19, X20, X21});
    a.ret();
}

// h_rt_json__w_bytes(x0 = wctx, x1 = src bytes, x2 = n)
void emitWBytes(Asm& a) {
    a.bind("h_rt_json__w_bytes");
    saveRegs(a, {X19, X20, X21});
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.mov(X21, X2);
    a.mov(X0, X19);
    a.mov(X1, X21);
    a.bl("h_rt_json__w_ensure");
    a.ldr(X9, X19, 0);   // buf
    a.ldr(X10, X19, 8);  // len
    a.movz(X11, 0);
    const std::string loop = a.newLabel("jwb_loop");
    const std::string done = a.newLabel("jwb_done");
    a.bind(loop);
    a.cmp(X11, X21);
    a.bcond(GE, done);
    a.add(X12, X20, X11);
    a.ldrb(X13, X12, 0);
    a.add(X14, X9, X10);
    a.add(X14, X14, X11);
    a.strb(X13, X14, 0);
    a.addi(X11, X11, 1);
    a.b(loop);
    a.bind(done);
    a.add(X10, X10, X21);
    a.str(X10, X19, 8);
    restoreRegs(a, {X19, X20, X21});
    a.ret();
}

// h_rt_json__w_byte(x0 = wctx, x1 = byte)
void emitWByte(Asm& a) {
    a.bind("h_rt_json__w_byte");
    saveRegs(a, {X19, X20});
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.mov(X0, X19);
    a.movz(X1, 1);
    a.bl("h_rt_json__w_ensure");
    a.ldr(X9, X19, 0);
    a.ldr(X10, X19, 8);
    a.add(X11, X9, X10);
    a.strb(X20, X11, 0);
    a.addi(X10, X10, 1);
    a.str(X10, X19, 8);
    restoreRegs(a, {X19, X20});
    a.ret();
}

// h_rt_json__w_static(x0 = wctx, x1 = static H String header label)
void emitWStatic(Asm& a) {
    a.bind("h_rt_json__w_static");
    a.ldr(X2, X1, 0);
    a.addi(X1, X1, 8);
    a.b("h_rt_json__w_bytes");
}

// h_rt_json__w_str(x0 = wctx, x1 = H String ptr)
void emitWStr(Asm& a) {
    a.bind("h_rt_json__w_str");
    a.ldur(X2, X1, -8);
    a.b("h_rt_json__w_bytes");
}

// h_rt_json__w_spaces(x0 = wctx, x1 = count)
void emitWSpaces(Asm& a) {
    a.bind("h_rt_json__w_spaces");
    saveRegs(a, {X19, X20, X21});
    a.mov(X19, X0);
    a.mov(X20, X1);
    const std::string done = a.newLabel("jwsp_done");
    const std::string loop = a.newLabel("jwsp_loop");
    const std::string fillDone = a.newLabel("jwsp_filldone");
    a.cmpi(X20, 0);
    a.bcond(LE, done);
    a.mov(X0, X19);
    a.mov(X1, X20);
    a.bl("h_rt_json__w_ensure");
    a.ldr(X21, X19, 0);  // buf
    a.ldr(X9, X19, 8);   // len
    a.movz(X10, 32);
    a.movz(X11, 0);
    a.bind(loop);
    a.cmp(X11, X20);
    a.bcond(GE, fillDone);
    a.add(X12, X21, X9);
    a.add(X12, X12, X11);
    a.strb(X10, X12, 0);
    a.addi(X11, X11, 1);
    a.b(loop);
    a.bind(fillDone);
    a.add(X9, X9, X20);
    a.str(X9, X19, 8);
    a.bind(done);
    restoreRegs(a, {X19, X20, X21});
    a.ret();
}

// h_rt_json__w_escaped(x0 = wctx, x1 = String): appends the JSON-escaped
// string, including surrounding quotes.  Mirrors json_escape_string.
void emitWEscaped(Asm& a) {
    a.bind("h_rt_json__w_escaped");
    saveRegs(a, {X19, X20, X21, X22, X23, X24});
    // X19 = wctx, X20 = s, X21 = len, X22 = i, X23 = c, X24 = high nibble.
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.ldur(X21, X20, -8);
    a.movz(X22, 0);
    const std::string loop = a.newLabel("jwec_loop");
    const std::string done = a.newLabel("jwec_done");
    const std::string escQuote = a.newLabel("jwec_quote");
    const std::string escBackslash = a.newLabel("jwec_bslash");
    const std::string escB = a.newLabel("jwec_b");
    const std::string escF = a.newLabel("jwec_f");
    const std::string escN = a.newLabel("jwec_n");
    const std::string escR = a.newLabel("jwec_r");
    const std::string escT = a.newLabel("jwec_t");
    const std::string escCtrl = a.newLabel("jwec_ctrl");
    const std::string escPair = a.newLabel("jwec_pair");
    const std::string hiSmall = a.newLabel("jwec_hismall");
    const std::string hiDone = a.newLabel("jwec_hidone");
    const std::string loSmall = a.newLabel("jwec_losmall");
    const std::string loDone = a.newLabel("jwec_lodone");
    auto wbyteImm = [&](int b) {
        a.mov(X0, X19);
        a.movz(X1, static_cast<uint16_t>(b));
        a.bl("h_rt_json__w_byte");
    };
    auto wbyteReg = [&](int r) {
        a.mov(X0, X19);
        a.mov(X1, r);
        a.bl("h_rt_json__w_byte");
    };
    wbyteImm(34);  // opening quote
    a.bind(loop);
    a.cmp(X22, X21);
    a.bcond(GE, done);
    a.add(X9, X20, X22);
    a.ldrb(X23, X9, 0);
    a.addi(X22, X22, 1);
    a.cmpi(X23, 34);
    a.bcond(EQ, escQuote);
    a.cmpi(X23, 92);
    a.bcond(EQ, escBackslash);
    a.cmpi(X23, 8);
    a.bcond(EQ, escB);
    a.cmpi(X23, 12);
    a.bcond(EQ, escF);
    a.cmpi(X23, 10);
    a.bcond(EQ, escN);
    a.cmpi(X23, 13);
    a.bcond(EQ, escR);
    a.cmpi(X23, 9);
    a.bcond(EQ, escT);
    a.cmpi(X23, 0x20);
    a.bcond(LT, escCtrl);
    // Raw byte.
    wbyteReg(X23);
    a.b(loop);
    a.bind(escQuote);
    a.movz(X23, 34);
    a.b(escPair);
    a.bind(escBackslash);
    a.movz(X23, 92);
    a.b(escPair);
    a.bind(escB);
    a.movz(X23, 98);
    a.b(escPair);
    a.bind(escF);
    a.movz(X23, 102);
    a.b(escPair);
    a.bind(escN);
    a.movz(X23, 110);
    a.b(escPair);
    a.bind(escR);
    a.movz(X23, 114);
    a.b(escPair);
    a.bind(escT);
    a.movz(X23, 116);
    a.b(escPair);
    a.bind(escPair);
    wbyteImm(92);  // backslash
    wbyteReg(X23);
    a.b(loop);
    a.bind(escCtrl);
    // \u00xx with lowercase hex digits.
    a.movz(X9, 4);
    a.lsrv(X24, X23, X9);
    a.movz(X9, 15);
    a.and_(X24, X24, X9);
    a.movz(X9, 15);
    a.and_(X23, X23, X9);
    a.cmpi(X24, 10);
    a.bcond(LT, hiSmall);
    a.addi(X24, X24, 87);
    a.b(hiDone);
    a.bind(hiSmall);
    a.addi(X24, X24, 48);
    a.bind(hiDone);
    a.cmpi(X23, 10);
    a.bcond(LT, loSmall);
    a.addi(X23, X23, 87);
    a.b(loDone);
    a.bind(loSmall);
    a.addi(X23, X23, 48);
    a.bind(loDone);
    wbyteImm(92);
    wbyteImm(117);
    wbyteImm(48);
    wbyteImm(48);
    wbyteReg(X24);
    wbyteReg(X23);
    a.b(loop);
    a.bind(done);
    wbyteImm(34);  // closing quote
    restoreRegs(a, {X19, X20, X21, X22, X23, X24});
    a.ret();
}

// h_rt_json__w_value(x0 = wctx, x1 = node, x2 = indent, x3 = depth)
// Mirrors json_write_value: indent == 0 compact, indent == 2 pretty.
void emitWValue(Asm& a, const JsonData& d) {
    a.bind("h_rt_json__w_value");
    saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    // X19 = wctx, X20 = node, X21 = indent, X22 = depth,
    // X23 = tag, X24 = payload, X25..X28 = loop state.
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.mov(X21, X2);
    a.mov(X22, X3);
    a.ldr(X23, X20, 0);
    a.ldr(X24, X20, 8);
    const std::string wDone = a.newLabel("jwv_done");
    const std::string tNull = a.newLabel("jwv_null");
    const std::string tBool = a.newLabel("jwv_bool");
    const std::string tBoolFalse = a.newLabel("jwv_boolfalse");
    const std::string tInt = a.newLabel("jwv_int");
    const std::string tFloat = a.newLabel("jwv_float");
    const std::string tString = a.newLabel("jwv_string");
    const std::string tArray = a.newLabel("jwv_array");
    const std::string tObject = a.newLabel("jwv_object");
    auto wbyte = [&](int b) {
        a.mov(X0, X19);
        a.movz(X1, static_cast<uint16_t>(b));
        a.bl("h_rt_json__w_byte");
    };
    a.cmpi(X23, 0);
    a.bcond(EQ, tNull);
    a.cmpi(X23, 1);
    a.bcond(EQ, tBool);
    a.cmpi(X23, 2);
    a.bcond(EQ, tInt);
    a.cmpi(X23, 3);
    a.bcond(EQ, tFloat);
    a.cmpi(X23, 4);
    a.bcond(EQ, tString);
    a.cmpi(X23, 5);
    a.bcond(EQ, tArray);
    a.cmpi(X23, 6);
    a.bcond(EQ, tObject);
    a.b(wDone);

    a.bind(tNull);
    a.mov(X0, X19);
    a.movAbs(X1, d.litNull);
    a.bl("h_rt_json__w_static");
    a.b(wDone);

    a.bind(tBool);
    a.cbz(X24, tBoolFalse);
    a.mov(X0, X19);
    a.movAbs(X1, d.litTrue);
    a.bl("h_rt_json__w_static");
    a.b(wDone);
    a.bind(tBoolFalse);
    a.mov(X0, X19);
    a.movAbs(X1, d.litFalse);
    a.bl("h_rt_json__w_static");
    a.b(wDone);

    a.bind(tInt);
    a.mov(X0, X24);
    a.bl("h_rt_i64_to_str");
    a.mov(X1, X0);
    a.mov(X0, X19);
    a.bl("h_rt_json__w_str");
    a.b(wDone);

    a.bind(tFloat);
    a.mov(X0, X24);
    a.bl("h_rt_json__format_double");
    a.mov(X1, X0);
    a.mov(X0, X19);
    a.bl("h_rt_json__w_str");
    a.b(wDone);

    a.bind(tString);
    a.mov(X0, X19);
    a.mov(X1, X24);
    a.bl("h_rt_json__w_escaped");
    a.b(wDone);

    // ---- array ----
    a.bind(tArray);
    a.ldr(X25, X24, 0);  // n
    const std::string arrNonEmpty = a.newLabel("jwv_arrne");
    const std::string arrLoop = a.newLabel("jwv_arrloop");
    const std::string arrNoComma = a.newLabel("jwv_arrnc");
    const std::string arrNoIndent = a.newLabel("jwv_arrni");
    const std::string arrAfter = a.newLabel("jwv_arrafter");
    const std::string arrClose = a.newLabel("jwv_arrclose");
    a.cbnz(X25, arrNonEmpty);
    wbyte(91);
    wbyte(93);
    a.b(wDone);
    a.bind(arrNonEmpty);
    wbyte(91);
    a.movz(X26, 0);  // k
    a.bind(arrLoop);
    a.cmp(X26, X25);
    a.bcond(GE, arrAfter);
    a.cbz(X26, arrNoComma);
    wbyte(44);
    a.bind(arrNoComma);
    a.cbz(X21, arrNoIndent);
    wbyte(10);
    a.addi(X1, X22, 1);
    a.mul(X1, X1, X21);
    a.mov(X0, X19);
    a.bl("h_rt_json__w_spaces");
    a.bind(arrNoIndent);
    a.addi(X9, X24, 16);
    a.ldrReg(X27, X9, X26);
    a.mov(X0, X19);
    a.mov(X1, X27);
    a.mov(X2, X21);
    a.addi(X3, X22, 1);
    a.bl("h_rt_json__w_value");
    a.addi(X26, X26, 1);
    a.b(arrLoop);
    a.bind(arrAfter);
    a.cbz(X21, arrClose);
    wbyte(10);
    a.mul(X1, X22, X21);
    a.mov(X0, X19);
    a.bl("h_rt_json__w_spaces");
    a.bind(arrClose);
    wbyte(93);
    a.b(wDone);

    // ---- object ----
    a.bind(tObject);
    a.ldr(X25, X24, 0);  // n
    const std::string objNonEmpty = a.newLabel("jwv_objne");
    const std::string objLoop = a.newLabel("jwv_objloop");
    const std::string objNoComma = a.newLabel("jwv_objnc");
    const std::string objNoIndent = a.newLabel("jwv_objni");
    const std::string objNoSpace = a.newLabel("jwv_objnsp");
    const std::string objAfter = a.newLabel("jwv_objafter");
    const std::string objClose = a.newLabel("jwv_objclose");
    a.cbnz(X25, objNonEmpty);
    wbyte(123);
    wbyte(125);
    a.b(wDone);
    a.bind(objNonEmpty);
    // Sorted keys: h_rt_map_keys + h_rt_arr_sort(keys, h_rt_str_cmp).
    a.mov(X0, X24);
    a.movz(X1, 0);
    a.bl("h_rt_map_keys");
    a.mov(X26, X0);  // keys array
    a.mov(X0, X26);
    a.movAbs(X1, "h_rt_str_cmp");
    a.bl("h_rt_arr_sort");
    wbyte(123);
    a.movz(X27, 0);  // k
    a.bind(objLoop);
    a.cmp(X27, X25);
    a.bcond(GE, objAfter);
    a.cbz(X27, objNoComma);
    wbyte(44);
    a.bind(objNoComma);
    a.cbz(X21, objNoIndent);
    wbyte(10);
    a.addi(X1, X22, 1);
    a.mul(X1, X1, X21);
    a.mov(X0, X19);
    a.bl("h_rt_json__w_spaces");
    a.bind(objNoIndent);
    a.addi(X9, X26, 16);
    a.ldrReg(X28, X9, X27);  // key String
    a.mov(X0, X19);
    a.mov(X1, X28);
    a.bl("h_rt_json__w_escaped");
    wbyte(58);  // ':'
    a.cbz(X21, objNoSpace);
    wbyte(32);
    a.bind(objNoSpace);
    a.mov(X0, X24);
    a.mov(X1, X28);
    a.movAbs(X2, "h_rt_str_eq");
    a.bl("h_rt_map_get");  // x0 = value, x1 = found
    a.mov(X1, X0);
    a.mov(X0, X19);
    a.mov(X2, X21);
    a.addi(X3, X22, 1);
    a.bl("h_rt_json__w_value");
    a.addi(X27, X27, 1);
    a.b(objLoop);
    a.bind(objAfter);
    a.cbz(X21, objClose);
    wbyte(10);
    a.mul(X1, X22, X21);
    a.mov(X0, X19);
    a.bl("h_rt_json__w_spaces");
    a.bind(objClose);
    wbyte(125);
    a.b(wDone);

    a.bind(wDone);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();
}

// h_rt_json__finish(x0 = wctx) -> x0 = String (copies the buffer)
void emitFinish(Asm& a) {
    a.bind("h_rt_json__finish");
    a.ldr(X1, X0, 8);
    a.ldr(X0, X0, 0);
    a.b("h_rt_str_from_buf");
}

// h_rt_json__write_start(x0 = node, x1 = indent) -> x0 = String
void emitWriteStart(Asm& a) {
    a.bind("h_rt_json__write_start");
    saveRegs(a, {X19, X20, X21});
    a.mov(X19, X0);  // node
    a.mov(X20, X1);  // indent
    a.movz(X0, 32);
    a.bl("h_rt_alloc");
    a.mov(X21, X0);  // wctx
    a.movz(X0, 64);
    a.bl("h_rt_alloc");
    a.str(X0, X21, 0);  // buf
    a.movz(X9, 0);
    a.str(X9, X21, 8);  // len
    a.movz(X9, 64);
    a.str(X9, X21, 16);  // cap
    a.movz(X9, 0);
    a.str(X9, X21, 24);
    a.mov(X0, X21);
    a.mov(X1, X19);
    a.mov(X2, X20);
    a.movz(X3, 0);
    a.bl("h_rt_json__w_value");
    a.mov(X0, X21);
    a.bl("h_rt_json__finish");
    restoreRegs(a, {X19, X20, X21});
    a.ret();
}

void emitStringifyAliases(Asm& a) {
    // h_rt_json_stringify / h_rt_json_to_string -> compact
    a.bind("h_rt_json_stringify");
    a.bind("h_rt_json_to_string");
    a.movz(X1, 0);
    a.b("h_rt_json__write_start");
    // h_rt_json_stringify_pretty / h_rt_json_to_pretty -> 2-space indent
    a.bind("h_rt_json_stringify_pretty");
    a.bind("h_rt_json_to_pretty");
    a.movz(X1, 2);
    a.b("h_rt_json__write_start");
}

// ---------------------------------------------------------------------------
// Equality
// ---------------------------------------------------------------------------

// h_rt_json__eq(x0 = a, x1 = b) -> x0 = 0/1
void emitEq(Asm& a) {
    a.bind("h_rt_json__eq");
    saveRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.mov(X19, X0);
    a.mov(X20, X1);
    a.ldr(X21, X19, 0);
    a.ldr(X22, X20, 0);
    const std::string retTrue = a.newLabel("jeq_true");
    const std::string retFalse = a.newLabel("jeq_false");
    const std::string eqDone = a.newLabel("jeq_done");
    const std::string scalarEq = a.newLabel("jeq_scalar");
    const std::string floatEq = a.newLabel("jeq_float");
    const std::string strEq = a.newLabel("jeq_str");
    const std::string arrEq = a.newLabel("jeq_arr");
    const std::string objEq = a.newLabel("jeq_obj");
    const std::string arrLoop = a.newLabel("jeq_arrloop");
    const std::string objLoop = a.newLabel("jeq_objloop");
    a.cmp(X21, X22);
    a.bcond(NE, retFalse);
    a.cmpi(X21, 0);
    a.bcond(EQ, retTrue);
    a.cmpi(X21, 1);
    a.bcond(EQ, scalarEq);
    a.cmpi(X21, 2);
    a.bcond(EQ, scalarEq);
    a.cmpi(X21, 3);
    a.bcond(EQ, floatEq);
    a.cmpi(X21, 4);
    a.bcond(EQ, strEq);
    a.cmpi(X21, 5);
    a.bcond(EQ, arrEq);
    a.cmpi(X21, 6);
    a.bcond(EQ, objEq);
    a.b(retFalse);

    a.bind(scalarEq);
    a.ldr(X9, X19, 8);
    a.ldr(X10, X20, 8);
    a.cmp(X9, X10);
    a.bcond(EQ, retTrue);
    a.b(retFalse);

    a.bind(floatEq);
    a.ldr(X9, X19, 8);
    a.ldr(X10, X20, 8);
    a.fmovDX(D0, X9);
    a.fmovDX(D1, X10);
    a.fcmp(D0, D1);
    a.cset(X0, EQ);
    a.b(eqDone);

    a.bind(strEq);
    a.ldr(X0, X19, 8);
    a.ldr(X1, X20, 8);
    a.bl("h_rt_str_eq");
    a.b(eqDone);

    a.bind(arrEq);
    a.ldr(X23, X19, 8);  // arrA
    a.ldr(X24, X20, 8);  // arrB
    a.ldr(X22, X23, 0);  // lenA
    a.ldr(X9, X24, 0);   // lenB
    a.cmp(X22, X9);
    a.bcond(NE, retFalse);
    a.movz(X21, 0);  // i
    a.bind(arrLoop);
    a.cmp(X21, X22);
    a.bcond(GE, retTrue);
    a.addi(X9, X23, 16);
    a.ldrReg(X0, X9, X21);
    a.addi(X9, X24, 16);
    a.ldrReg(X1, X9, X21);
    a.bl("h_rt_json__eq");
    a.cbz(X0, retFalse);
    a.addi(X21, X21, 1);
    a.b(arrLoop);

    a.bind(objEq);
    a.ldr(X23, X19, 8);  // mapA
    a.ldr(X24, X20, 8);  // mapB
    a.ldr(X22, X23, 0);  // lenA
    a.ldr(X9, X24, 0);   // lenB
    a.cmp(X22, X9);
    a.bcond(NE, retFalse);
    a.movz(X21, 0);  // i
    a.bind(objLoop);
    a.cmp(X21, X22);
    a.bcond(GE, retTrue);
    a.ldr(X25, X23, 16);  // entriesA
    a.add(X9, X21, X21);  // 2i
    a.add(X9, X9, X9);    // 4i
    a.add(X9, X9, X9);    // 8i
    a.add(X9, X9, X9);    // 16i
    a.add(X25, X25, X9);
    a.ldr(X26, X25, 0);  // key
    a.ldr(X27, X25, 8);  // valA
    a.mov(X0, X24);
    a.mov(X1, X26);
    a.movAbs(X2, "h_rt_str_eq");
    a.bl("h_rt_map_get");  // x0 = valB, x1 = found
    a.cbz(X1, retFalse);
    a.mov(X1, X0);
    a.mov(X0, X27);
    a.bl("h_rt_json__eq");
    a.cbz(X0, retFalse);
    a.addi(X21, X21, 1);
    a.b(objLoop);

    a.bind(retTrue);
    a.movz(X0, 1);
    a.b(eqDone);
    a.bind(retFalse);
    a.movz(X0, 0);
    a.bind(eqDone);
    restoreRegs(a, {X19, X20, X21, X22, X23, X24, X25, X26, X27, X28});
    a.ret();

    // Public entry: tail-call the recursive implementation.
    a.bind("h_rt_json_eq");
    a.b("h_rt_json__eq");
}

// ---------------------------------------------------------------------------
// Predicates, accessors and len
// ---------------------------------------------------------------------------

void emitPredicates(Asm& a) {
    static const char* names[7] = {
        "h_rt_json_is_null",  "h_rt_json_is_bool",  "h_rt_json_is_int",
        "h_rt_json_is_float", "h_rt_json_is_string", "h_rt_json_is_array",
        "h_rt_json_is_object",
    };
    for (int tag = 0; tag < 7; ++tag) {
        a.bind(names[tag]);
        a.ldr(X9, X0, 0);
        a.cmpi(X9, static_cast<uint32_t>(tag));
        a.cset(X0, EQ);
        a.ret();
    }
}

void emitAccessors(Asm& a) {
    // h_rt_json_as_bool(x0 = node) -> Option<Bool>
    a.bind("h_rt_json_as_bool");
    {
        std::string none = a.newLabel("jasb_none");
        a.ldr(X9, X0, 0);
        a.cmpi(X9, 1);
        a.bcond(NE, none);
        a.ldr(X0, X0, 8);
        a.b("h_rt_str_make_some");
        a.bind(none);
        a.b("h_rt_str_make_none");
    }

    // h_rt_json_as_int(x0 = node) -> Option<Int>
    a.bind("h_rt_json_as_int");
    {
        std::string none = a.newLabel("jasi_none");
        a.ldr(X9, X0, 0);
        a.cmpi(X9, 2);
        a.bcond(NE, none);
        a.ldr(X0, X0, 8);
        a.b("h_rt_str_make_some");
        a.bind(none);
        a.b("h_rt_str_make_none");
    }

    // h_rt_json_as_float(x0 = node) -> Option<Float> (Float or Int)
    a.bind("h_rt_json_as_float");
    {
        std::string fromFloat = a.newLabel("jasf_float");
        std::string fromInt = a.newLabel("jasf_int");
        a.ldr(X9, X0, 0);
        a.cmpi(X9, 3);
        a.bcond(EQ, fromFloat);
        a.cmpi(X9, 2);
        a.bcond(EQ, fromInt);
        a.b("h_rt_str_make_none");
        a.bind(fromFloat);
        a.ldr(X0, X0, 8);
        a.b("h_rt_str_make_some");
        a.bind(fromInt);
        a.ldr(X9, X0, 8);
        a.scvtf(D0, X9);
        a.fmovXD(X0, D0);
        a.b("h_rt_str_make_some");
    }

    // h_rt_json_as_string(x0 = node) -> Option<String>
    a.bind("h_rt_json_as_string");
    {
        std::string none = a.newLabel("jass_none");
        a.ldr(X9, X0, 0);
        a.cmpi(X9, 4);
        a.bcond(NE, none);
        a.ldr(X0, X0, 8);
        a.b("h_rt_str_make_some");
        a.bind(none);
        a.b("h_rt_str_make_none");
    }

    // h_rt_json_as_array(x0 = node) -> Option<Array<Json>> (copy)
    a.bind("h_rt_json_as_array");
    {
        std::string none = a.newLabel("jasa_none");
        saveRegs(a, {X19});
        a.mov(X19, X0);
        a.ldr(X9, X19, 0);
        a.cmpi(X9, 5);
        a.bcond(NE, none);
        a.ldr(X0, X19, 8);
        a.bl("h_rt_arr_clone_shallow");
        restoreRegs(a, {X19});
        a.b("h_rt_str_make_some");
        a.bind(none);
        restoreRegs(a, {X19});
        a.b("h_rt_str_make_none");
    }

    // h_rt_json_as_object(x0 = node) -> Option<Map<String,Json>> (copy)
    a.bind("h_rt_json_as_object");
    {
        std::string none = a.newLabel("jaso_none");
        saveRegs(a, {X19});
        a.mov(X19, X0);
        a.ldr(X9, X19, 0);
        a.cmpi(X9, 6);
        a.bcond(NE, none);
        a.ldr(X0, X19, 8);
        a.movAbs(X1, "h_rt_str_eq");
        a.movz(X2, 0);
        a.movz(X3, 0);
        a.bl("h_rt_map_clone");
        restoreRegs(a, {X19});
        a.b("h_rt_str_make_some");
        a.bind(none);
        restoreRegs(a, {X19});
        a.b("h_rt_str_make_none");
    }

    // h_rt_json_get(x0 = node, x1 = key String) -> Option<Json>
    a.bind("h_rt_json_get");
    {
        std::string none = a.newLabel("jasg_none");
        saveRegs(a, {X19});
        a.mov(X19, X0);
        a.ldr(X9, X19, 0);
        a.cmpi(X9, 6);
        a.bcond(NE, none);
        a.ldr(X0, X19, 8);
        a.movAbs(X2, "h_rt_str_eq");
        a.bl("h_rt_map_get");  // x0 = value, x1 = found
        a.cbz(X1, none);
        restoreRegs(a, {X19});
        a.b("h_rt_str_make_some");
        a.bind(none);
        restoreRegs(a, {X19});
        a.b("h_rt_str_make_none");
    }

    // h_rt_json_at(x0 = node, x1 = idx Int) -> Option<Json>
    a.bind("h_rt_json_at");
    {
        std::string none = a.newLabel("jasa2_none");
        a.ldr(X9, X0, 0);
        a.cmpi(X9, 5);
        a.bcond(NE, none);
        a.cmpi(X1, 0);
        a.bcond(LT, none);
        a.ldr(X10, X0, 8);   // arr
        a.ldr(X11, X10, 0);  // len
        a.cmp(X1, X11);
        a.bcond(GE, none);
        a.addi(X10, X10, 16);
        a.ldrReg(X0, X10, X1);
        a.b("h_rt_str_make_some");
        a.bind(none);
        a.b("h_rt_str_make_none");
    }

    // h_rt_json_len(x0 = node) -> Int
    a.bind("h_rt_json_len");
    {
        std::string lstr = a.newLabel("jlen_str");
        std::string larr = a.newLabel("jlen_arr");
        std::string lobj = a.newLabel("jlen_obj");
        a.ldr(X9, X0, 0);
        a.cmpi(X9, 4);
        a.bcond(EQ, lstr);
        a.cmpi(X9, 5);
        a.bcond(EQ, larr);
        a.cmpi(X9, 6);
        a.bcond(EQ, lobj);
        a.movz(X0, 0);
        a.ret();
        a.bind(lstr);
        a.ldr(X0, X0, 8);
        a.ldur(X0, X0, -8);
        a.ret();
        a.bind(larr);
        a.ldr(X0, X0, 8);
        a.ldr(X0, X0, 0);
        a.ret();
        a.bind(lobj);
        a.ldr(X0, X0, 8);
        a.ldr(X0, X0, 0);
        a.ret();
    }
}

}  // namespace

void emitNativeJsonRuntime(a64::Asm& a) {
    JsonData d = emitData(a);
    emitNodeHelper(a);
    emitFailHelper(a, d);
    emitSkipWs(a);
    emitMatchLit(a);
    emitReadHex4(a, d);
    emitAppendUtf8(a);
    emitParseString(a, d);
    emitParseNumber(a, d);
    emitFailUnexpected(a, d);
    emitParseValue(a, d);
    emitParse(a, d);
    emitConstructors(a);
    emitFormatDouble(a, d);
    emitWEnsure(a);
    emitWBytes(a);
    emitWByte(a);
    emitWStatic(a);
    emitWStr(a);
    emitWSpaces(a);
    emitWEscaped(a);
    emitWValue(a, d);
    emitFinish(a);
    emitWriteStart(a);
    emitStringifyAliases(a);
    emitEq(a);
    emitPredicates(a);
    emitAccessors(a);
}
