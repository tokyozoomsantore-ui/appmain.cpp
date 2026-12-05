#include <windows.h>
#include <wchar.h>
#include <stdio.h>
#include <stdarg.h>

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

bool TryEvaluateArithmetic(const wchar_t* input, wchar_t* output, size_t outputCapacity) {
    double left = 0.0;
    double right = 0.0;
    wchar_t op = L'\0';

    if (swscanf(input, L" %lf %lc %lf", &left, &op, &right) != 3) {
        return false;
    }

    if (op == L'+') {
        FormatWideString(output, outputCapacity, L"%.6g です。", left + right);
        return true;
    }
    if (op == L'-') {
        FormatWideString(output, outputCapacity, L"%.6g です。", left - right);
        return true;
    }
    if (op == L'*' || op == L'x' || op == L'X') {
        FormatWideString(output, outputCapacity, L"%.6g です。", left * right);
        return true;
    }
    if (op == L'/') {
        if (right == 0.0) {
            CopyWideString(output, outputCapacity, L"0 では割れません。");
            return true;
        }
        FormatWideString(output, outputCapacity, L"%.6g です。", left / right);
        return true;
    }

    return false;
}

void BuildReply(const wchar_t* input, wchar_t* reply, size_t replyCapacity) {
    ++g_replyCount;
    g_rngState ^= static_cast<unsigned int>(g_replyCount) * 2654435761u ^ GetTickCount();
    const unsigned int r = NextRandom();

    if (TryEvaluateArithmetic(input, reply, replyCapacity)) {
        return;
    }

    if (ContainsWide(input, L"クリア") || ContainsWide(input, L"clear")) {
        g_messageCount = 0;
        CopyWideString(reply, replyCapacity, L"履歴を消去しました。");
        return;
    }

    if (ContainsWide(input, L"時刻") || ContainsWide(input, L"時間") || ContainsWide(input, L"何時")) {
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

    if (ContainsWide(input, L"状態") || ContainsWide(input, L"メモリ")) {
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

    if (ContainsWide(input, L"？") || ContainsWide(input, L"?") || ContainsWide(input, L"なぜ") || ContainsWide(input, L"どう")) {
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
        L"その方向で進める場合、まずはどこから手をつけるのがよさそうですか？"
    };
    CopyWideString(reply, replyCapacity, kGeneralReplies[r % 4]);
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

    static const wchar_t* const kQuickLabels[5] = { L"状態", L"時刻", L"12 + 34", L"クリア", L"終了" };
    const int quickCount = 5;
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
        static const wchar_t* const kQuickCommands[4] = { L"状態", L"時刻", L"12 + 34", L"クリア" };
        const int quickCount = 5;  // 4 commands + 終了 button
        const int quickWidth = (rcQuick.right - rcQuick.left - kMargin * (quickCount - 1)) / quickCount;
        for (int i = 0; i < quickCount; ++i) {
            RECT btn = {
                rcQuick.left + i * (quickWidth + kMargin),
                rcQuick.top,
                rcQuick.left + i * (quickWidth + kMargin) + quickWidth,
                rcQuick.bottom
            };
            if (PtInRect(&btn, pt)) {
                if (i < 4) {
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
        AppendMessage(Speaker::Ai, L"起動しました。メッセージを入力するか下のボタンを押してください。");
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
