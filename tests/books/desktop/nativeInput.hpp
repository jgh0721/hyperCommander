#pragma once

#include "tests/nativeTestInput.hpp"
#include <QAbstractButton>
#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QDir>
#include <QPointer>
#include <QMenu>
#include <QScopeGuard>
#include <QFileInfo>
#include <thread>
#include <atomic>
#include <RestartManager.h>
#pragma comment(lib, "Rstrtmgr.lib")

namespace hc::tests::desktop
{
    inline HWND windowOf(QWidget* Widget)
    {
        return Widget ? reinterpret_cast<HWND>(Widget->window()->winId()) : nullptr;
    }

    // 파일을 붙들고 있는 프로그램의 이름과 PID를 돌려준다.
    inline QStringList holders(const QString& Path)
    {
        DWORD Session = 0;
        wchar_t Key[CCH_RM_SESSION_KEY + 1]{};
        if (RmStartSession(&Session, 0, Key)) return {"no session"};
        const auto End = qScopeGuard([&] { RmEndSession(Session); });
        const auto Native = QDir::toNativeSeparators(Path).toStdWString();
        LPCWSTR Files[] = {Native.c_str()};
        if (RmRegisterResources(Session, 1, Files, 0, nullptr, 0, nullptr)) return {"not registered"};
        RM_PROCESS_INFO Info[16]{};
        UINT Need = 0, Count = 16;
        DWORD Reason = 0;
        const auto Code = RmGetList(Session, &Need, &Count, Info, &Reason);
        QStringList Result{QString("code %1 self %2").arg(Code).arg(GetCurrentProcessId())};
        if (!Code) for (UINT I = 0; I < Count; ++I)
            Result.append(QString("%1:%2").arg(Info[I].Process.dwProcessId).arg(QString::fromWCharArray(Info[I].strAppName)));
        return Result;
    }

    inline bool nativeEnabled()
    {
        return qEnvironmentVariable("HC_INPUT_NATIVE_VM") == "1" && qEnvironmentVariable("HC_BOOK_SMOKE") != "1";
    }

    inline HWND focused()
    {
        GUITHREADINFO Info{sizeof(Info)};
        return GetGUIThreadInfo(0, &Info) ? Info.hwndFocus : nullptr;
    }

    inline void traceFocus(const char* Action)
    {
        auto* Widget = QApplication::focusWidget();
        qInfo() << Action << "foreground" << GetForegroundWindow() << "focus" << GetFocus()
                << "native" << focused() << "widget" << Widget;
    }

    inline bool front(HWND Window)
    {
        if (!nativeEnabled() || !Window || !IsWindowVisible(Window)) return false;
        const auto Foreground = GetForegroundWindow();
        if (Foreground == Window) return true;
        // Qt 팝업 메뉴는 활성화되지 않고 소유 창도 없다. 우리 프로그램이 앞에 있으면 된다.
        auto* Menu = QApplication::activePopupWidget();
        DWORD Process = 0;
        GetWindowThreadProcessId(Foreground, &Process);
        return Menu && windowOf(Menu) == Window && Process == GetCurrentProcessId();
    }

    inline bool key(HWND Target, std::initializer_list<WORD> Keys)
    {
        if (!front(Target) || !focused()) { traceFocus("key rejected"); return false; }
        QList<INPUT> Events;
        for (WORD Code : Keys) {
            INPUT E{};
            E.type = INPUT_KEYBOARD;
            E.ki.wVk = Code;
            if (Code >= VK_PRIOR && Code <= VK_DOWN) E.ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
            Events.append(E);
        }
        for (int I = int(Events.size()) - 1; I >= 0; --I) {
            INPUT Up = Events[I];
            Up.ki.dwFlags |= KEYEVENTF_KEYUP;
            Events.append(Up);
        }
        traceFocus("key");
        return SendInput(UINT(Events.size()), Events.data(), sizeof(INPUT)) == UINT(Events.size());
    }

    inline bool type(HWND Target, const QString& Text)
    {
        if (!front(Target) || !focused() || Text.isEmpty()) return false;
        // 자판에 있는 글자는 실제 키로 누른다. 가상 문자(VK_PACKET)는 '-' 다음 글자가 '-'로 바뀐다.
        for (auto Ch : Text) {
            const auto Code = Ch.unicode() < 128 ? VkKeyScanW(Ch.unicode()) : SHORT(-1);
            QList<INPUT> Events;
            const auto Add = [&](WORD Virtual, DWORD Flags) {
                INPUT E{};
                E.type = INPUT_KEYBOARD;
                E.ki.wVk = Virtual;
                E.ki.wScan = Virtual ? WORD(MapVirtualKeyW(Virtual, MAPVK_VK_TO_VSC)) : WORD(Ch.unicode());
                E.ki.dwFlags = Flags | (Virtual ? 0 : KEYEVENTF_UNICODE);
                Events.append(E);
            };
            const bool Shift = Code != -1 && HIBYTE(Code) & 1;
            const WORD Virtual = Code == -1 || HIBYTE(Code) > 1 ? 0 : LOBYTE(Code);
            if (Shift) Add(VK_SHIFT, 0);
            Add(Virtual, 0);
            Add(Virtual, KEYEVENTF_KEYUP);
            if (Shift) Add(VK_SHIFT, KEYEVENTF_KEYUP);
            if (SendInput(UINT(Events.size()), Events.data(), sizeof(INPUT)) != UINT(Events.size())) return false;
            QTest::qWait(8);
        }
        return true;
    }

    inline POINT screenPoint(QWidget* Widget, QPoint At)
    {
        auto* Window = Widget->window();
        const auto Pos = Widget->mapTo(Window, At) * Window->devicePixelRatioF();
        POINT Point{Pos.x(), Pos.y()};
        if (!ClientToScreen(windowOf(Window), &Point)) return {-1,-1};
        return Point;
    }

    inline bool moveTo(POINT Point)
    {
        const auto X = Point.x - GetSystemMetrics(SM_XVIRTUALSCREEN);
        const auto Y = Point.y - GetSystemMetrics(SM_YVIRTUALSCREEN);
        const auto W = GetSystemMetrics(SM_CXVIRTUALSCREEN), H = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (X < 0 || Y < 0 || X >= W || Y >= H) return false;
        INPUT E{};
        E.type = INPUT_MOUSE;
        E.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        E.mi.dx = LONG((65536LL * X + 32768) / W);
        E.mi.dy = LONG((65536LL * Y + 32768) / H);
        return SendInput(1, &E, sizeof(E)) == 1;
    }

    inline bool mouse(DWORD Flags, int Wheel = 0)
    {
        INPUT E{};
        E.type = INPUT_MOUSE;
        E.mi.dwFlags = Flags;
        E.mi.mouseData = DWORD(Wheel);
        return SendInput(1, &E, sizeof(E)) == 1;
    }

    inline bool point(QWidget* Widget, QPoint At, int Clicks = 1)
    {
        // 목록이 들어오면 화면이 밀린다. 자리가 잠깐이라도 멈춘 뒤에 누른다.
        const QPointer<QWidget> Alive = Widget;
        QPoint Last(-1,-1);
        QElapsedTimer Still;
        Still.start();
        if (!QTest::qWaitFor([&] {
            if (!Alive) return true;
            const auto Now = Alive->mapTo(Alive->window(), At);
            if (Now != Last) { Last = Now; Still.restart(); }
            return Still.elapsed() >= 120;
        }, 3000)) return false;
        if (!Alive || !Widget->isVisible() || !Widget->isEnabled()) return false;
        auto Target = windowOf(Widget);
        auto Position = screenPoint(Widget, At);
        if (!front(Target) || GetAncestor(WindowFromPoint(Position), GA_ROOT) != Target || !moveTo(Position)) {
            traceFocus("mouse rejected");
            // 무엇이 그 자리를 덮었는지 남긴다. 다른 프로그램의 알림일 수도 있다.
            const auto Say = [](const char* Name, HWND Window) {
                wchar_t Class[128]{}, Title[128]{};
                DWORD Process = 0;
                GetWindowThreadProcessId(Window, &Process);
                GetClassNameW(Window, Class, 128);
                GetWindowTextW(Window, Title, 128);
                RECT Area{};
                GetWindowRect(Window, &Area);
                qInfo().noquote() << Name << Window << QString::fromWCharArray(Class) << QString::fromWCharArray(Title) << "pid" << Process
                    << "own" << (Process == GetCurrentProcessId()) << Area.left << Area.top << Area.right << Area.bottom;
            };
            const auto Hit = WindowFromPoint(Position);
            POINT Cursor{};
            GetCursorPos(&Cursor);
            qInfo() << "point" << Position.x << Position.y << "cursor" << Cursor.x << Cursor.y << "front" << front(Target);
            Say("target", Target);
            Say("target owner", GetAncestor(Target, GA_ROOTOWNER));
            Say("hit", Hit);
            Say("hit root", GetAncestor(Hit, GA_ROOT));
            return false;
        }
        if (!Clicks) return mouse(MOUSEEVENTF_WHEEL, -WHEEL_DELTA);
        const bool Right = Clicks < 0;
        for (int I = 0; I < qAbs(Clicks); ++I) {
            // 같은 시각의 두 누름은 Qt가 두 번 누르기로 보지 않는다. 사람 손의 간격을 둔다.
            if (I) QTest::qWait(90);
            if (!front(Target) || !mouse(Right ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN)
                || !mouse(Right ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP)) return false;
        }
        return true;
    }

    inline bool click(QWidget* Widget, int Clicks = 1)
    {
        return Widget && point(Widget, Widget->rect().center(), Clicks);
    }

    inline bool drag(QWidget* Tile, QWidget* Tree, QPoint Destination)
    {
        if (!Tile || !Tree || !front(windowOf(Tile))) return false;
        const auto Target = windowOf(Tile);
        const auto Start = screenPoint(Tile, Tile->rect().center()), End = screenPoint(Tree, Destination);
        if (GetAncestor(WindowFromPoint(Start), GA_ROOT) != Target || GetAncestor(WindowFromPoint(End), GA_ROOT) != Target) return false;
        // QDrag::exec 안에서도 손을 뗄 수 있게 마우스 이동만 다른 스레드에서 보낸다.
        std::atomic_bool Done = false, Ok = false;
        std::jthread Hand([&] {
            auto Finish = qScopeGuard([&] { Done = true; });
            if (GetForegroundWindow() != Target || !moveTo(Start) || !mouse(MOUSEEVENTF_LEFTDOWN)) return;
            auto Release = qScopeGuard([&] { if (!mouse(MOUSEEVENTF_LEFTUP)) Ok = false; });
            Sleep(140);
            for (int I = 1; I <= 26; ++I) {
                if (GetForegroundWindow() != Target || !moveTo({Start.x + (End.x - Start.x) * I / 26,
                        Start.y + (End.y - Start.y) * I / 26})) return;
                Sleep(20);
            }
            Sleep(210);
            Ok = true;
        });
        return QTest::qWaitFor([&] { return Done.load(); }, 3000) && Ok.load();
    }

    // 다른 프로그램의 알림에 가려도 우리 창과 그 안의 뷰어 창을 그대로 얻는다.
    inline QImage capture(HWND Window)
    {
        RECT Area{};
        if (!GetWindowRect(Window, &Area)) return {};
        QImage Result(Area.right - Area.left, Area.bottom - Area.top, QImage::Format_RGB32);
        const auto Screen = GetDC(nullptr);
        const auto Memory = CreateCompatibleDC(Screen);
        const auto Bitmap = CreateCompatibleBitmap(Screen, Result.width(), Result.height());
        const auto Old = SelectObject(Memory, Bitmap);
        const bool Drawn = PrintWindow(Window, Memory, 2 /* PW_RENDERFULLCONTENT */);
        SelectObject(Memory, Old);
        BITMAPINFO Info{{sizeof(BITMAPINFOHEADER), Result.width(), -Result.height(), 1, 32, BI_RGB}};
        const bool Read = Drawn && GetDIBits(Memory, Bitmap, 0, UINT(Result.height()), Result.bits(), &Info, DIB_RGB_COLORS) == Result.height();
        DeleteObject(Bitmap);
        DeleteDC(Memory);
        ReleaseDC(nullptr, Screen);
        if (!Read) return {};
        RECT Inner{};
        POINT Corner{};
        GetClientRect(Window, &Inner);
        ClientToScreen(Window, &Corner);
        return Result.copy(Corner.x - Area.left, Corner.y - Area.top, Inner.right, Inner.bottom);
    }

    inline QAbstractButton* button(QWidget* Root, const QString& Name)
    {
        if (Root) for (auto* B : Root->findChildren<QAbstractButton*>())
            if (B->isVisible() && (B->objectName() == Name || B->accessibleName() == Name ||
                B->text().remove('&') == Name)) return B;
        return nullptr;
    }
}
