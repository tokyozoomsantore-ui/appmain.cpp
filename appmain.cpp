#include <windows.h>
#include <wchar.h>
#include <stdio.h>
#include <stdarg.h>
#include <math.h>

namespace {

constexpr int kMaxMessages   = 64;
constexpr int kMaxTextLength = 256;
constexpr int kMaxInputLength = 128;

constexpr int kSendButtonWidth = 64;
constexpr int kHeaderHeight    = 32;
constexpr int kQuickBarHeight  = 32;
constexpr int kInputBarHeight  = 36;
constexpr int kMargin          = 6;

enum class Speaker {
    Ai,
    User
};

struct Message {
    Speaker speaker;
    wchar_t text[kMaxTextLength];
};

Message g_messages[kMaxMessages];
int g_messageCount = 0;

wchar_t g_inputText[kMaxInputLength] = L"";
int g_inputLength = 0;

int g_replyCount = 0;
unsigned int g_rngState = 0x13579BDFu;

// --- Conversation memory (v2) ---
wchar_t g_userName[64] = L"";

struct Fact {
    wchar_t key[48];
    wchar_t value[96];
};
Fact g_facts[16];
int g_factCount = 0;

double g_lastAnswer = 0.0;
bool g_hasAnswer = false;
int g_lastFallback = -1;

unsigned int NextRandom() {
    g_rngState ^= g_rngState << 13;
    g_rngState ^= g_rngState >> 17;
    g_rngState ^= g_rngState << 5;
    return g_rngState;
}

void CopyWideString(wchar_t* dest, size_t destCapacity, const wchar_t* src) {
    if (dest == nullptr || destCapacity == 0) {
        return;
    }
    if (src == nullptr) {
        dest[0] = L'\0';
        return;
    }
    wcsncpy(dest, src, destCapacity - 1);
    dest[destCapacity - 1] = L'\0';
}

// _snwprintf does not guarantee a terminating null character when the
// output is truncated, so route formatting through this helper instead.
void FormatWideString(wchar_t* dest, size_t destCapacity, const wchar_t* format, ...) {
    if (dest == nullptr || destCapacity == 0 || format == nullptr) {
        return;
    }
    va_list args;
    va_start(args, format);
    // _vsnwprintf exists in MSVC and in the MinGW/CE runtimes (the CE
    // runtime does not declare the C99 vswprintf), so use it everywhere
    // and always force termination.
    _vsnwprintf(dest, destCapacity - 1, format, args);
    va_end(args);
    dest[destCapacity - 1] = L'\0';
}

void AppendMessage(Speaker speaker, const wchar_t* text) {
    if (text == nullptr || text[0] == L'\0') {
        return;
    }
    if (g_messageCount >= kMaxMessages) {
        for (int i = 1; i < kMaxMessages; ++i) {
            g_messages[i - 1] = g_messages[i];
        }
        g_messageCount = kMaxMessages - 1;
    }
    g_messages[g_messageCount].speaker = speaker;
    CopyWideString(g_messages[g_messageCount].text, kMaxTextLength, text);
    ++g_messageCount;
}

bool ContainsWide(const wchar_t* haystack, const wchar_t* needle) {
    if (haystack == nullptr || needle == nullptr || needle[0] == L'\0') {
        return false;
    }
    return wcsstr(haystack, needle) != nullptr;
}

bool EqualsWide(const wchar_t* a, const wchar_t* b) {
    if (a == nullptr || b == nullptr) {
        return false;
    }
    return wcscmp(a, b) == 0;
}

bool StartsWithWide(const wchar_t* text, const wchar_t* prefix) {
    if (text == nullptr || prefix == nullptr) {
        return false;
    }
    return wcsncmp(text, prefix, wcslen(prefix)) == 0;
}

// Normalizes input for matching: full-width ASCII becomes half-width,
// the full-width space becomes a normal space, multiplication/division
// signs become * and /, ASCII letters are lowercased, and runs of
// spaces are collapsed with the ends trimmed.
wchar_t NormalizeChar(wchar_t c) {
    if (c == 0x3000) {
        return L' ';
    }
    if (c >= 0xFF01 && c <= 0xFF5E) {
        c = static_cast<wchar_t>(c - 0xFEE0);
    }
    if (c == 0x00D7) {
        return L'*';
    }
    if (c == 0x00F7) {
        return L'/';
    }
    if (c == 0x2212) {
        return L'-';
    }
    if (c >= L'A' && c <= L'Z') {
        return static_cast<wchar_t>(c - L'A' + L'a');
    }
    return c;
}

void NormalizeCopy(wchar_t* dest, size_t destCapacity, const wchar_t* src) {
    if (dest == nullptr || destCapacity == 0) {
        return;
    }
    if (src == nullptr) {
        dest[0] = L'\0';
        return;
    }
    size_t w = 0;
    bool lastWasSpace = true;
    for (size_t i = 0; src[i] != L'\0' && w + 1 < destCapacity; ++i) {
        const wchar_t c = NormalizeChar(src[i]);
        if (c == L' ') {
            if (lastWasSpace) {
                continue;
            }
            lastWasSpace = true;
        } else {
            lastWasSpace = false;
        }
        dest[w++] = c;
    }
    while (w > 0 && dest[w - 1] == L' ') {
        --w;
    }
    dest[w] = L'\0';
}

void TrimSpaces(wchar_t* text) {
    if (text == nullptr) {
        return;
    }
    size_t len = wcslen(text);
    while (len > 0 && text[len - 1] == L' ') {
        text[--len] = L'\0';
    }
    size_t start = 0;
    while (text[start] == L' ') {
        ++start;
    }
    if (start > 0) {
        size_t i = 0;
        while (text[start] != L'\0') {
            text[i++] = text[start++];
        }
        text[i] = L'\0';
    }
}

void StripSuffixOnce(wchar_t* text, const wchar_t* suffix) {
    const size_t len = wcslen(text);
    const size_t slen = wcslen(suffix);
    if (len >= slen && wcscmp(text + len - slen, suffix) == 0) {
        text[len - slen] = L'\0';
    }
}

void StripTrailingFillers(wchar_t* text) {
    for (int i = 0; i < 3; ++i) {
        const size_t before = wcslen(text);
        StripSuffixOnce(text, L" ");
        StripSuffixOnce(text, L"です");
        StripSuffixOnce(text, L"だよ");
        StripSuffixOnce(text, L"だ");
        StripSuffixOnce(text, L"。");
        StripSuffixOnce(text, L"を");
        if (wcslen(text) == before) {
            break;
        }
    }
    TrimSpaces(text);
}

// --- Arithmetic: recursive-descent expression parser (v2) ---
// Supports + - * / % ^, parentheses, unary minus, decimals, and the
// identifier "ans" for the previous answer. Input must already be
// normalized. The whole input must be consumed for a match.
struct ExprParser {
    const wchar_t* p;
    bool ok;
    bool divZero;
};

void ExprSkipSpaces(ExprParser& ps) {
    while (*ps.p == L' ') {
        ++ps.p;
    }
}

double ParseExpression(ExprParser& ps);

double ParsePrimary(ExprParser& ps) {
    ExprSkipSpaces(ps);
    if (*ps.p == L'(') {
        ++ps.p;
        const double value = ParseExpression(ps);
        ExprSkipSpaces(ps);
        if (*ps.p == L')') {
            ++ps.p;
        } else {
            ps.ok = false;
        }
        return value;
    }
    if (StartsWithWide(ps.p, L"ans")) {
        ps.p += 3;
        if (!g_hasAnswer) {
            ps.ok = false;
            return 0.0;
        }
        return g_lastAnswer;
    }
    double value = 0.0;
    double fracScale = 0.1;
    bool anyDigit = false;
    bool seenDot = false;
    while ((*ps.p >= L'0' && *ps.p <= L'9') || (*ps.p == L'.' && !seenDot)) {
        if (*ps.p == L'.') {
            seenDot = true;
            ++ps.p;
            continue;
        }
        anyDigit = true;
        if (!seenDot) {
            value = value * 10.0 + static_cast<double>(*ps.p - L'0');
        } else {
            value += static_cast<double>(*ps.p - L'0') * fracScale;
            fracScale /= 10.0;
        }
        ++ps.p;
    }
    if (!anyDigit) {
        ps.ok = false;
        return 0.0;
    }
    return value;
}

double ParseUnary(ExprParser& ps) {
    ExprSkipSpaces(ps);
    if (*ps.p == L'-') {
        ++ps.p;
        return -ParseUnary(ps);
    }
    if (*ps.p == L'+') {
        ++ps.p;
        return ParseUnary(ps);
    }
    return ParsePrimary(ps);
}

double ParsePower(ExprParser& ps) {
    const double base = ParseUnary(ps);
    if (!ps.ok) {
        return 0.0;
    }
    ExprSkipSpaces(ps);
    if (*ps.p == L'^') {
        ++ps.p;
        const double exponent = ParsePower(ps);
        if (!ps.ok) {
            return 0.0;
        }
        return pow(base, exponent);
    }
    return base;
}

double ParseTerm(ExprParser& ps) {
    double value = ParsePower(ps);
    while (ps.ok) {
        ExprSkipSpaces(ps);
        const wchar_t op = *ps.p;
        if (op != L'*' && op != L'/' && op != L'%') {
            break;
        }
        ++ps.p;
        const double rhs = ParsePower(ps);
        if (!ps.ok) {
            return 0.0;
        }
        if (op == L'*') {
            value *= rhs;
        } else {
            if (rhs == 0.0) {
                ps.divZero = true;
                ps.ok = false;
                return 0.0;
            }
            value = (op == L'/') ? value / rhs : fmod(value, rhs);
        }
    }
    return value;
}

double ParseExpression(ExprParser& ps) {
    double value = ParseTerm(ps);
    while (ps.ok) {
        ExprSkipSpaces(ps);
        const wchar_t op = *ps.p;
        if (op != L'+' && op != L'-') {
            break;
        }
        ++ps.p;
        const double rhs = ParseTerm(ps);
        if (!ps.ok) {
            return 0.0;
        }
        value = (op == L'+') ? value + rhs : value - rhs;
    }
    return value;
}

bool TryEvaluateExpression(const wchar_t* norm, wchar_t* output, size_t outputCapacity) {
    bool hasDigit = false;
    for (const wchar_t* p = norm; *p != L'\0'; ++p) {
        if (*p >= L'0' && *p <= L'9') {
            hasDigit = true;
            break;
        }
    }
    if (!hasDigit && !ContainsWide(norm, L"ans")) {
        return false;
    }

    ExprParser ps;
    ps.p = norm;
    ps.ok = true;
    ps.divZero = false;
    const double value = ParseExpression(ps);
    ExprSkipSpaces(ps);
    if (ps.divZero) {
        CopyWideString(output, outputCapacity, L"0 では割れません。");
        return true;
    }
    if (!ps.ok || *ps.p != L'\0') {
        return false;
    }
    g_lastAnswer = value;
    g_hasAnswer = true;
    FormatWideString(output, outputCapacity, L"%.6g です。", value);
    return true;
}

// --- Unit conversion (v2) ---
// Finds the first number in the input, then converts between the two
// unit names present; whichever unit appears later is the target.
bool ParseFirstNumber(const wchar_t* text, double& outValue) {
    const wchar_t* p = text;
    while (*p != L'\0' && !(*p >= L'0' && *p <= L'9')) {
        ++p;
    }
    if (*p == L'\0') {
        return false;
    }
    double value = 0.0;
    double fracScale = 0.1;
    bool seenDot = false;
    while ((*p >= L'0' && *p <= L'9') || (*p == L'.' && !seenDot)) {
        if (*p == L'.') {
            seenDot = true;
            ++p;
            continue;
        }
        if (!seenDot) {
            value = value * 10.0 + static_cast<double>(*p - L'0');
        } else {
            value += static_cast<double>(*p - L'0') * fracScale;
            fracScale /= 10.0;
        }
        ++p;
    }
    outValue = value;
    return true;
}

const wchar_t* FindAny(const wchar_t* text, const wchar_t* a, const wchar_t* b) {
    const wchar_t* pa = (a != nullptr) ? wcsstr(text, a) : nullptr;
    const wchar_t* pb = (b != nullptr) ? wcsstr(text, b) : nullptr;
    if (pa == nullptr) {
        return pb;
    }
    if (pb == nullptr) {
        return pa;
    }
    return (pa < pb) ? pa : pb;
}

bool TryConvertUnits(const wchar_t* norm, wchar_t* output, size_t outputCapacity) {
    double value = 0.0;
    if (!ParseFirstNumber(norm, value)) {
        return false;
    }

    const wchar_t* posKg = FindAny(norm, L"kg", L"キログラム");
    const wchar_t* posKm = FindAny(norm, L"km", L"キロメートル");
    if (posKm == nullptr && posKg == nullptr) {
        posKm = wcsstr(norm, L"キロ");
    }
    const wchar_t* posLb = FindAny(norm, L"ポンド", L"lb");
    const wchar_t* posCm = FindAny(norm, L"cm", L"センチ");
    const wchar_t* posIn = FindAny(norm, L"インチ", L"inch");
    const wchar_t* posMi = FindAny(norm, L"マイル", L"mile");
    const wchar_t* posC = FindAny(norm, L"℃", L"摂氏");
    const wchar_t* posF = FindAny(norm, L"華氏", L"°f");

    double result = 0.0;
    const wchar_t* unit = nullptr;
    if (posKg != nullptr && posLb != nullptr) {
        if (posKg < posLb) {
            result = value * 2.20462;
            unit = L" ポンド";
        } else {
            result = value / 2.20462;
            unit = L" kg";
        }
    } else if (posCm != nullptr && posIn != nullptr) {
        if (posCm < posIn) {
            result = value / 2.54;
            unit = L" インチ";
        } else {
            result = value * 2.54;
            unit = L" cm";
        }
    } else if (posKm != nullptr && posMi != nullptr) {
        if (posKm < posMi) {
            result = value * 0.621371;
            unit = L" マイル";
        } else {
            result = value / 0.621371;
            unit = L" km";
        }
    } else if (posC != nullptr && posF != nullptr) {
        if (posC < posF) {
            result = value * 9.0 / 5.0 + 32.0;
            unit = L" °F";
        } else {
            result = (value - 32.0) * 5.0 / 9.0;
            unit = L" °C";
        }
    } else {
        return false;
    }

    FormatWideString(output, outputCapacity, L"%.6g%ls です。", result, unit);
    return true;
}

// --- Memory: user name and facts (v2) ---
bool TryHandleName(const wchar_t* norm, wchar_t* reply, size_t replyCapacity) {
    if (ContainsWide(norm, L"あなたの名前") || ContainsWide(norm, L"君の名前")) {
        CopyWideString(reply, replyCapacity, L"私は appmain です。Brain の上で動く簡易 AI です。");
        return true;
    }
    const wchar_t* marker = wcsstr(norm, L"名前は");
    if (marker != nullptr) {
        wchar_t name[64];
        CopyWideString(name, 64, marker + 3);
        StripSuffixOnce(name, L"？");
        StripSuffixOnce(name, L"?");
        StripTrailingFillers(name);
        if (name[0] != L'\0') {
            CopyWideString(g_userName, 64, name);
            FormatWideString(reply, replyCapacity, L"%ls さんですね。覚えました。", g_userName);
            return true;
        }
    }
    if (ContainsWide(norm, L"私の名前") || ContainsWide(norm, L"僕の名前") ||
        ContainsWide(norm, L"俺の名前") || ContainsWide(norm, L"わたしの名前") ||
        ContainsWide(norm, L"名前は")) {
        if (g_userName[0] != L'\0') {
            FormatWideString(reply, replyCapacity, L"あなたは %ls さんです。", g_userName);
        } else {
            CopyWideString(reply, replyCapacity, L"まだ聞いていません。「名前は ○○」と送ると覚えます。");
        }
        return true;
    }
    return false;
}

void StoreFact(const wchar_t* key, const wchar_t* value) {
    for (int i = 0; i < g_factCount; ++i) {
        if (EqualsWide(g_facts[i].key, key)) {
            CopyWideString(g_facts[i].value, 96, value);
            return;
        }
    }
    if (g_factCount < 16) {
        CopyWideString(g_facts[g_factCount].key, 48, key);
        CopyWideString(g_facts[g_factCount].value, 96, value);
        ++g_factCount;
    }
}

const wchar_t* FindFact(const wchar_t* key) {
    for (int i = 0; i < g_factCount; ++i) {
        if (EqualsWide(g_facts[i].key, key)) {
            return g_facts[i].value;
        }
    }
    return nullptr;
}

bool TryHandleFact(const wchar_t* norm, wchar_t* reply, size_t replyCapacity) {
    // Recall by exact key.
    const wchar_t* exact = FindFact(norm);
    if (exact != nullptr) {
        FormatWideString(reply, replyCapacity, L"%ls は %ls です。", norm, exact);
        return true;
    }

    // Memorize: "<key>は<value>、覚えて"
    const wchar_t* memorize = wcsstr(norm, L"覚えて");
    const wchar_t* ha = wcsstr(norm, L"は");
    if (memorize != nullptr && ha != nullptr && ha < memorize) {
        wchar_t key[48];
        const size_t keyLen = static_cast<size_t>(ha - norm);
        if (keyLen > 0 && keyLen < 48) {
            wcsncpy(key, norm, keyLen);
            key[keyLen] = L'\0';
            TrimSpaces(key);
            wchar_t value[96];
            const size_t valLen = static_cast<size_t>(memorize - (ha + 1));
            if (valLen > 0 && valLen < 96) {
                wcsncpy(value, ha + 1, valLen);
                value[valLen] = L'\0';
                StripTrailingFillers(value);
                if (key[0] != L'\0' && value[0] != L'\0') {
                    StoreFact(key, value);
                    FormatWideString(reply, replyCapacity, L"覚えました。「%ls」は「%ls」です。", key, value);
                    return true;
                }
            }
        }
        CopyWideString(reply, replyCapacity, L"覚え方が分かりませんでした。「○○は△△、覚えて」の形で送ってください。");
        return true;
    }

    // Recall: "<key>は何" / "<key>はなに"
    const wchar_t* ask = wcsstr(norm, L"は何");
    size_t askLen = 2;
    if (ask == nullptr) {
        ask = wcsstr(norm, L"はなに");
        askLen = 3;
    }
    if (ask != nullptr && ask != norm) {
        wchar_t key[48];
        const size_t keyLen = static_cast<size_t>(ask - norm);
        UNREFERENCED_PARAMETER(askLen);
        if (keyLen > 0 && keyLen < 48) {
            wcsncpy(key, norm, keyLen);
            key[keyLen] = L'\0';
            TrimSpaces(key);
            const wchar_t* value = FindFact(key);
            if (value != nullptr) {
                FormatWideString(reply, replyCapacity, L"%ls は %ls です。", key, value);
            } else {
                FormatWideString(reply, replyCapacity, L"「%ls」はまだ覚えていません。", key);
            }
            return true;
        }
    }
    return false;
}

// --- Built-in knowledge (v2) ---
bool TryKnowledge(const wchar_t* norm, wchar_t* reply, size_t replyCapacity) {
    static const struct {
        const wchar_t* key;
        const wchar_t* answer;
    } kKnowledge[] = {
        { L"円周率", L"円周率は約 3.1415926535 です。" },
        { L"富士山", L"富士山の標高は 3,776 m です。" },
        { L"光の速さ", L"光の速さは真空中で約 299,792 km/s です。" },
        { L"月までの距離", L"地球から月までの平均距離は約 384,400 km です。" },
        { L"一番大きい惑星", L"太陽系で一番大きい惑星は木星です。" },
        { L"一番小さい惑星", L"太陽系で一番小さい惑星は水星です。" },
        { L"日本の首都", L"日本の首都は東京です。" },
        { L"水の沸点", L"水の沸点は 1 気圧で 100 ℃ です。" },
        { L"年は何日", L"1 年は 365 日、うるう年は 366 日です。" },
        { L"日本一高い山", L"日本一高い山は富士山で、標高 3,776 m です。" },
        { L"世界一高い山", L"世界一高い山はエベレストで、標高 8,848 m です。" },
    };
    const int count = static_cast<int>(sizeof(kKnowledge) / sizeof(kKnowledge[0]));
    for (int i = 0; i < count; ++i) {
        if (ContainsWide(norm, kKnowledge[i].key)) {
            CopyWideString(reply, replyCapacity, kKnowledge[i].answer);
            return true;
        }
    }
    return false;
}

void BuildReply(const wchar_t* input, wchar_t* reply, size_t replyCapacity) {
    ++g_replyCount;
    g_rngState ^= static_cast<unsigned int>(g_replyCount) * 2654435761u ^ GetTickCount();
    const unsigned int r = NextRandom();

    wchar_t norm[kMaxInputLength];
    NormalizeCopy(norm, kMaxInputLength, input);

    if (TryEvaluateExpression(norm, reply, replyCapacity)) {
        return;
    }

    if (ContainsWide(norm, L"クリア") || ContainsWide(norm, L"clear")) {
        g_messageCount = 0;
        CopyWideString(reply, replyCapacity, L"履歴を消去しました。");
        return;
    }

    if (TryHandleName(norm, reply, replyCapacity)) {
        return;
    }

    if (TryHandleFact(norm, reply, replyCapacity)) {
        return;
    }

    if (ContainsWide(norm, L"ヘルプ") || ContainsWide(norm, L"help") ||
        ContainsWide(norm, L"何ができる") || ContainsWide(norm, L"使い方")) {
        CopyWideString(
            reply,
            replyCapacity,
            L"できること: 計算（括弧・累乗 ^・ans 対応）、時刻と日付、状態、単位変換（kg と ポンド、cm と インチ、km と マイル、℃ と 華氏）、サイコロ、じゃんけん、おみくじ、名前と事実の記憶（「○○は△△、覚えて」）です。"
        );
        return;
    }

    if (ContainsWide(norm, L"何日") || ContainsWide(norm, L"何曜日") || ContainsWide(norm, L"日付")) {
        static const wchar_t* const kWeekdays[7] = { L"日", L"月", L"火", L"水", L"木", L"金", L"土" };
        SYSTEMTIME st;
        GetLocalTime(&st);
        const int dow = (st.wDayOfWeek >= 0 && st.wDayOfWeek < 7) ? st.wDayOfWeek : 0;
        FormatWideString(
            reply,
            replyCapacity,
            L"今日は %04d 年 %02d 月 %02d 日（%ls 曜日）です。",
            st.wYear,
            st.wMonth,
            st.wDay,
            kWeekdays[dow]
        );
        return;
    }

    if (ContainsWide(norm, L"時刻") || ContainsWide(norm, L"時間") || ContainsWide(norm, L"何時")) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        FormatWideString(
            reply,
            replyCapacity,
            L"現在時刻は %04d/%02d/%02d %02d:%02d:%02d です。",
            st.wYear,
            st.wMonth,
            st.wDay,
            st.wHour,
            st.wMinute,
            st.wSecond
        );
        return;
    }

    if (ContainsWide(norm, L"状態") || ContainsWide(norm, L"メモリ")) {
        MEMORYSTATUS ms;
        ZeroMemory(&ms, sizeof(ms));
        ms.dwLength = sizeof(ms);
        GlobalMemoryStatus(&ms);
        FormatWideString(
            reply,
            replyCapacity,
            L"空き物理メモリ: %lu KB / 応答回数: %d",
            static_cast<unsigned long>(ms.dwAvailPhys / 1024),
            g_replyCount
        );
        return;
    }

    if (TryConvertUnits(norm, reply, replyCapacity)) {
        return;
    }

    if (ContainsWide(norm, L"サイコロ")) {
        FormatWideString(reply, replyCapacity, L"サイコロは %d です。", static_cast<int>(NextRandom() % 6) + 1);
        return;
    }

    if (ContainsWide(norm, L"おみくじ")) {
        static const wchar_t* const kFortunes[6] = { L"大吉", L"中吉", L"吉", L"小吉", L"末吉", L"凶" };
        static const int kFortuneIndex[10] = { 0, 0, 1, 1, 2, 2, 2, 3, 4, 5 };
        const int idx = kFortuneIndex[NextRandom() % 10];
        FormatWideString(reply, replyCapacity, L"おみくじは %ls です。", kFortunes[idx]);
        return;
    }

    // Rock-paper-scissors: グー=0, チョキ=1, パー=2.
    int userHand = -1;
    if (ContainsWide(norm, L"グー")) {
        userHand = 0;
    } else if (ContainsWide(norm, L"チョキ")) {
        userHand = 1;
    } else if (ContainsWide(norm, L"パー")) {
        userHand = 2;
    }
    if (ContainsWide(norm, L"じゃんけん") || (userHand >= 0 && wcslen(norm) <= 4)) {
        static const wchar_t* const kHands[3] = { L"グー", L"チョキ", L"パー" };
        if (userHand < 0) {
            CopyWideString(reply, replyCapacity, L"じゃんけんをしましょう。グー、チョキ、パーのどれかを送ってください。");
            return;
        }
        const int aiHand = static_cast<int>(NextRandom() % 3);
        const wchar_t* judge = L"あいこです。";
        if ((userHand == 0 && aiHand == 1) || (userHand == 1 && aiHand == 2) || (userHand == 2 && aiHand == 0)) {
            judge = L"あなたの勝ちです。";
        } else if (userHand != aiHand) {
            judge = L"私の勝ちです。";
        }
        FormatWideString(reply, replyCapacity, L"私は %ls。%ls", kHands[aiHand], judge);
        return;
    }

    if (TryKnowledge(norm, reply, replyCapacity)) {
        return;
    }

    if (ContainsWide(norm, L"あなたは誰") || ContainsWide(norm, L"君は誰") || ContainsWide(norm, L"お前は誰")) {
        CopyWideString(reply, replyCapacity, L"私は appmain です。Brain の上でオフラインで動く簡易 AI で、計算と物知りと記憶が仕事です。");
        return;
    }

    SYSTEMTIME stNow;
    GetLocalTime(&stNow);
    if (ContainsWide(norm, L"おはよう")) {
        if (stNow.wHour >= 11) {
            CopyWideString(reply, replyCapacity, L"もう日中ですね。こんにちは。");
        } else {
            CopyWideString(reply, replyCapacity, L"おはようございます。");
        }
        return;
    }
    if (ContainsWide(norm, L"こんにちは") || ContainsWide(norm, L"こんにちわ")) {
        CopyWideString(reply, replyCapacity, (stNow.wHour >= 17) ? L"もう夕方ですね。こんばんは。" : L"こんにちは。");
        return;
    }
    if (ContainsWide(norm, L"こんばんは")) {
        CopyWideString(reply, replyCapacity, L"こんばんは。");
        return;
    }
    if (ContainsWide(norm, L"ありがとう")) {
        static const wchar_t* const kThanks[3] = {
            L"どういたしまして。",
            L"いつでもどうぞ。",
            L"お役に立ててうれしいです。"
        };
        CopyWideString(reply, replyCapacity, kThanks[r % 3]);
        return;
    }
    if (ContainsWide(norm, L"さようなら") || ContainsWide(norm, L"バイバイ")) {
        CopyWideString(reply, replyCapacity, L"さようなら。また話しましょう。");
        return;
    }
    if (ContainsWide(norm, L"おやすみ")) {
        CopyWideString(reply, replyCapacity, L"おやすみなさい。");
        return;
    }
    if (ContainsWide(norm, L"疲れた")) {
        CopyWideString(reply, replyCapacity, L"お疲れさまです。少し休んでください。");
        return;
    }
    if (ContainsWide(norm, L"眠い")) {
        CopyWideString(reply, replyCapacity, L"無理せず、眠れるなら少し寝た方がいいです。");
        return;
    }
    if (ContainsWide(norm, L"うれしい") || ContainsWide(norm, L"嬉しい")) {
        CopyWideString(reply, replyCapacity, L"それはよかったです。");
        return;
    }
    if (ContainsWide(norm, L"悲しい") || ContainsWide(norm, L"つらい")) {
        CopyWideString(reply, replyCapacity, L"大変でしたね。話せることがあれば聞きます。");
        return;
    }

    const bool isQuestion = ContainsWide(norm, L"？") || ContainsWide(norm, L"?") ||
                            ContainsWide(norm, L"なぜ") || ContainsWide(norm, L"どうして");
    if (isQuestion) {
        if (ContainsWide(norm, L"何") || ContainsWide(norm, L"誰") || ContainsWide(norm, L"どこ") ||
            ContainsWide(norm, L"いつ") || ContainsWide(norm, L"なぜ")) {
            CopyWideString(reply, replyCapacity, L"すみません、それは分かりません。「ヘルプ」と送ると、できることを表示します。");
            return;
        }
        static const wchar_t* const kQuestionReplies[] = {
            L"前提条件によって答えが変わります。どの環境や条件を想定していますか？",
            L"まずは一番優先したい目的を 1 つ決めると整理しやすくなります。",
            L"具体的な動きや期待する結果を教えてもらえれば、そこに絞って考えられます。"
        };
        CopyWideString(reply, replyCapacity, kQuestionReplies[r % 3]);
        return;
    }

    static const wchar_t* const kGeneralReplies[] = {
        L"了解しました。その内容で次に進めたいことはありますか？",
        L"なるほど。もう少し詳しい条件ややりたいことを教えてください。",
        L"受け取りました。別の視点や確認したい点があれば続けてどうぞ。",
        L"その方向で進める場合、まずはどこから手をつけるのがよさそうですか？",
        L"分かりました。計算や時刻ならすぐ答えられます。",
        L"記録しました。他に気になることはありますか？"
    };
    int idx = static_cast<int>(NextRandom() % 6);
    if (idx == g_lastFallback) {
        idx = (idx + 1) % 6;
    }
    g_lastFallback = idx;
    CopyWideString(reply, replyCapacity, kGeneralReplies[idx]);
}

void SubmitInput(HWND hwnd, const wchar_t* text) {
    if (text == nullptr || text[0] == L'\0') {
        return;
    }

    AppendMessage(Speaker::User, text);

    wchar_t reply[kMaxTextLength];
    BuildReply(text, reply, kMaxTextLength);
    AppendMessage(Speaker::Ai, reply);

    g_inputText[0] = L'\0';
    g_inputLength = 0;
    InvalidateRect(hwnd, nullptr, TRUE);
}

void GetLayoutRects(HWND hwnd, RECT& outHeader, RECT& outLog, RECT& outQuick, RECT& outInput, RECT& outSend) {
    RECT client;
    GetClientRect(hwnd, &client);
    const int w = client.right - client.left;
    const int h = client.bottom - client.top;

    outHeader.left = kMargin;
    outHeader.top = kMargin;
    outHeader.right = w - kMargin;
    outHeader.bottom = kMargin + kHeaderHeight;

    const int inputTop = h - kMargin - kInputBarHeight;
    const int quickTop = inputTop - kMargin - kQuickBarHeight;

    outQuick.left = kMargin;
    outQuick.top = quickTop;
    outQuick.right = w - kMargin;
    outQuick.bottom = quickTop + kQuickBarHeight;

    outSend.left = w - kMargin - kSendButtonWidth;
    outSend.top = inputTop;
    outSend.right = w - kMargin;
    outSend.bottom = inputTop + kInputBarHeight;

    outInput.left = kMargin;
    outInput.top = inputTop;
    outInput.right = outSend.left - kMargin;
    outInput.bottom = inputTop + kInputBarHeight;

    outLog.left = kMargin;
    outLog.top = outHeader.bottom + kMargin;
    outLog.right = w - kMargin;
    outLog.bottom = quickTop - kMargin;
    if (outLog.bottom < outLog.top + 16) {
        outLog.bottom = outLog.top + 16;
    }
}

void RenderWindow(HWND hwnd, HDC hdc) {
    RECT client;
    GetClientRect(hwnd, &client);

    HBRUSH bgBrush = CreateSolidBrush(RGB(20, 22, 26));
    FillRect(hdc, &client, bgBrush);
    DeleteObject(bgBrush);

    RECT rcHeader, rcLog, rcQuick, rcInput, rcSend;
    GetLayoutRects(hwnd, rcHeader, rcLog, rcQuick, rcInput, rcSend);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(140, 210, 255));
    DrawTextW(hdc, L"appmain (CE 6.0 / SH-5)", -1, &rcHeader, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    int y = rcLog.bottom;
    for (int i = g_messageCount - 1; i >= 0; --i) {
        wchar_t line[kMaxTextLength + 16];
        const wchar_t* prefix = (g_messages[i].speaker == Speaker::User) ? L"YOU: " : L"AI: ";
        FormatWideString(line, kMaxTextLength + 16, L"%ls%ls", prefix, g_messages[i].text);

        RECT calc = { 0, 0, rcLog.right - rcLog.left - 8, 0 };
        DrawTextW(hdc, line, -1, &calc, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
        int lineHeight = calc.bottom - calc.top;
        if (lineHeight < 18) {
            lineHeight = 18;
        }

        y -= lineHeight;
        if (y < rcLog.top) {
            break;
        }

        RECT itemRect = { rcLog.left + 4, y, rcLog.right - 4, y + lineHeight };
        SetTextColor(
            hdc,
            (g_messages[i].speaker == Speaker::User) ? RGB(170, 225, 255) : RGB(240, 240, 240)
        );
        DrawTextW(hdc, line, -1, &itemRect, DT_LEFT | DT_WORDBREAK);
        y -= 4;
    }

    static const wchar_t* const kQuickLabels[6] = { L"状態", L"時刻", L"ヘルプ", L"サイコロ", L"クリア", L"終了" };
    const int quickCount = 6;
    const int quickWidth = (rcQuick.right - rcQuick.left - kMargin * (quickCount - 1)) / quickCount;
    for (int i = 0; i < quickCount; ++i) {
        RECT btn = {
            rcQuick.left + i * (quickWidth + kMargin),
            rcQuick.top,
            rcQuick.left + i * (quickWidth + kMargin) + quickWidth,
            rcQuick.bottom
        };
        Rectangle(hdc, btn.left, btn.top, btn.right, btn.bottom);
        SetTextColor(hdc, RGB(255, 255, 255));
        DrawTextW(hdc, kQuickLabels[i], -1, &btn, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    Rectangle(hdc, rcInput.left, rcInput.top, rcInput.right, rcInput.bottom);
    RECT inputTextRect = { rcInput.left + 6, rcInput.top, rcInput.right - 6, rcInput.bottom };
    SetTextColor(hdc, RGB(255, 255, 255));
    DrawTextW(
        hdc,
        (g_inputLength > 0) ? g_inputText : L"入力してください",
        -1,
        &inputTextRect,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE
    );

    Rectangle(hdc, rcSend.left, rcSend.top, rcSend.right, rcSend.bottom);
    SetTextColor(hdc, RGB(255, 255, 255));
    DrawTextW(hdc, L"送信", -1, &rcSend, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void HandleLeftButtonDown(HWND hwnd, int x, int y) {
    RECT rcHeader, rcLog, rcQuick, rcInput, rcSend;
    GetLayoutRects(hwnd, rcHeader, rcLog, rcQuick, rcInput, rcSend);

    POINT pt = { x, y };
    if (PtInRect(&rcSend, pt)) {
        if (g_inputLength > 0) {
            SubmitInput(hwnd, g_inputText);
        } else {
            SubmitInput(hwnd, L"状態");
        }
        return;
    }

    if (PtInRect(&rcQuick, pt)) {
        static const wchar_t* const kQuickCommands[5] = { L"状態", L"時刻", L"ヘルプ", L"サイコロ", L"クリア" };
        const int quickCount = 6;  // 5 commands + 終了 button
        const int quickWidth = (rcQuick.right - rcQuick.left - kMargin * (quickCount - 1)) / quickCount;
        for (int i = 0; i < quickCount; ++i) {
            RECT btn = {
                rcQuick.left + i * (quickWidth + kMargin),
                rcQuick.top,
                rcQuick.left + i * (quickWidth + kMargin) + quickWidth,
                rcQuick.bottom
            };
            if (PtInRect(&btn, pt)) {
                if (i < 5) {
                    SubmitInput(hwnd, kQuickCommands[i]);
                } else {
                    DestroyWindow(hwnd);
                }
                return;
            }
        }
    }
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        AppendMessage(Speaker::Ai, L"起動しました。「ヘルプ」と送ると、できることを表示します。");
        return 0;

    case WM_CHAR: {
        const wchar_t ch = static_cast<wchar_t>(wParam);
        if (ch == L'\r' || ch == L'\n') {
            if (g_inputLength > 0) {
                SubmitInput(hwnd, g_inputText);
            }
        } else if (ch == L'\b') {
            if (g_inputLength > 0) {
                g_inputText[--g_inputLength] = L'\0';
                InvalidateRect(hwnd, nullptr, TRUE);
            }
        } else if (ch >= 32 && g_inputLength < kMaxInputLength - 1) {
            g_inputText[g_inputLength++] = ch;
            g_inputText[g_inputLength] = L'\0';
            InvalidateRect(hwnd, nullptr, TRUE);
        }
        return 0;
    }

    case WM_LBUTTONDOWN:
        HandleLeftButtonDown(hwnd, static_cast<int>(LOWORD(lParam)), static_cast<int>(HIWORD(lParam)));
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        if (hdc != nullptr) {
            RenderWindow(hwnd, hdc);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

// Windows CE is Unicode-only, and its entry point is called WinMain
// even though the command line is wide. Desktop Windows built with
// UNICODE expects the same function to be named wWinMain instead.
#if defined(_WIN32_WCE)
#define APPMAIN_ENTRY_POINT WinMain
#else
#define APPMAIN_ENTRY_POINT wWinMain
#endif

int WINAPI APPMAIN_ENTRY_POINT(
    HINSTANCE hInstance,
    HINSTANCE hPrevInstance,
    LPWSTR lpCmdLine,
    int nCmdShow) {
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);
    UNREFERENCED_PARAMETER(nCmdShow);

    const wchar_t* className = L"AppMainCe6Sh5WindowClass";
    WNDCLASSW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = className;

    if (RegisterClassW(&wc) == 0) {
        return 1;
    }

    const int screenWidth = GetSystemMetrics(SM_CXSCREEN);
    const int screenHeight = GetSystemMetrics(SM_CYSCREEN);

    HWND hwnd = CreateWindowExW(
        0,
        className,
        L"appmain",
        WS_POPUP | WS_VISIBLE,
        0,
        0,
        screenWidth,
        screenHeight,
        nullptr,
        nullptr,
        hInstance,
        nullptr
    );

    if (hwnd == nullptr) {
        return 1;
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return static_cast<int>(msg.wParam);
}
