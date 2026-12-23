#include "stdafx.h"

/// 모듈

/// UIs
#include "UniqueLibs/qtDialogCaption.hpp"

/// 기타 헤더파일
#include "nativeTestInput.hpp"

/// 고유 라이브러리
#include "UniqueLibs/bundledFonts.hpp"
#include "UniqueLibs/inputIndicatorSettings.hpp"
#include "UniqueLibs/productTheme.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/InputPopup.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractNativeEventFilter>
#include <QCloseEvent>
#include <QComboBox>
#include <QFrame>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSaveFile>
#include <QScopeGuard>
#include <QScreen>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QtTest>
#include <imm.h>

using fm::ui::InputIndicator;
using fm::ui::InputIndicatorOptions;
using fm::ui::InputLanguage;
using hc::ui::InputIndicatorSettings;

namespace
{
    bool Save(const QString& Directory, const QJsonObject& Text)
    {
        QSaveFile File(hc::defaults::edit::SettingsFile(Directory));
        return File.open(QIODevice::WriteOnly)
            && File.write(QJsonDocument(QJsonObject{{"documentViews", QJsonObject{{"textView", Text}}}}).toJson()) > 0 && File.commit();
    }
    // Pixels of the drawn colour in a field, from the screen when the platform has one.
    int Count(QWidget* Field, const QColor& Color)
    {
        const auto Image = Field->grab().toImage();
        int Result = 0;
        for (int Y = 0; Y < Image.height(); ++Y)
            for (int X = 0; X < Image.width(); ++X) Result += Image.pixelColor(X, Y) == Color;
        return Result;
    }
}

class InputIndicatorProductTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        hc::fonts::RegisterBundledFonts();
        auto& Theme = fm::style::ThemeManager::instance();
        Theme.setDesign(hc::theme::ProductDesign);
        Theme.setScheme(fm::style::ThemeManager::Scheme::Light);
        Theme.install(*qApp);
    }

    void defaultsWithoutSettingsFile()
    {
        QTemporaryDir Folder;
        for (const auto* Program : {InputIndicatorSettings::Commander, InputIndicatorSettings::Search,
                 InputIndicatorSettings::Document, InputIndicatorSettings::Compare}) {
            const InputIndicatorSettings Settings(Folder.path(), Program);
            QCOMPARE(Settings.Indicator().options(), InputIndicatorOptions{});
        }
    }

    void eachProgramReadsItsOwnSwitch()
    {
        QTemporaryDir Folder;
        QVERIFY(Save(Folder.path(), {{"caretInputSearch", false}, {"caretHangul", 2}, {"caretLanguage", 3}}));
        for (const auto* Program : {InputIndicatorSettings::Commander, InputIndicatorSettings::Search,
                 InputIndicatorSettings::Document, InputIndicatorSettings::Compare}) {
            const InputIndicatorSettings Settings(Folder.path(), Program);
            QCOMPARE(Settings.Indicator().options().enabled, Program != InputIndicatorSettings::Search);
            QCOMPARE(Settings.Indicator().options().composition, int(InputIndicatorOptions::Block));
            QCOMPARE(Settings.Indicator().options().language, int(InputIndicatorOptions::Tag));
        }
    }

    void savedSettingsApplyWithoutRestart()
    {
        QTemporaryDir Folder;
        const InputIndicatorSettings Settings(Folder.path(), InputIndicatorSettings::Commander);
        const auto& Options = Settings.Indicator().options();
        // The file appears later, is replaced (QSaveFile) and replaced again.
        QVERIFY(Save(Folder.path(), {{"caretLanguage", 2}}));
        QTRY_COMPARE(Options.language, 2);
        QVERIFY(Save(Folder.path(), {{"caretLanguage", 2}, {"caretHangul", 3}, {"caretInputCommander", false}}));
        QTRY_VERIFY(!Options.enabled);
        QCOMPARE(Options.composition, 3);
        QVERIFY(Save(Folder.path(), {{"caretLanguage", 4}, {"caretInputCommander", true}}));
        QTRY_VERIFY(Options.enabled);
        QCOMPARE(Options.language, 4);
        QCOMPARE(Options.composition, 1);
        // A broken file keeps the last settings.
        {
            QFile File(hc::defaults::edit::SettingsFile(Folder.path()));
            QVERIFY(File.open(QIODevice::WriteOnly) && File.write("{") == 1);
        }
        QTest::qWait(250);
        QCOMPARE(Options.language, 4);
    }

    void badgeKeepsOffTheDialogBand()
    {
        QTemporaryDir Folder;
        InputIndicatorSettings Settings(Folder.path(), InputIndicatorSettings::Commander);
        auto& Indicator = const_cast<InputIndicator&>(Settings.Indicator());
        Indicator.setLanguageReader([](const QWidget*) { return InputLanguage::Hangul; });
        QDialog Dialog;
        Dialog.resize(420, 200);
        auto* Layout = new QVBoxLayout(&Dialog);
        Layout->setContentsMargins(0, 0, 0, 0);
        Layout->setSpacing(0);
        auto* Band = new QWidget;
        Band->setFixedHeight(48);
        auto *First = new QLineEdit("first"), *Second = new QLineEdit("second");
        Layout->addWidget(Band);
        Layout->addWidget(First);
        Layout->addSpacing(30);
        Layout->addWidget(Second);
        Layout->addStretch();
        hc::ui::DialogCaption::Attach(&Dialog, Band);
        Dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Dialog));
        Dialog.activateWindow();
        const auto Top = [&](QLineEdit* Field) {
            const auto Caret = Field->inputMethodQuery(Qt::ImCursorRectangle).toRect();
            return Field->mapToGlobal(Caret.topLeft()).y();
        };
        First->setFocus();
        QTRY_VERIFY(Indicator.badge() && Indicator.badge()->isVisible());
        QTRY_VERIFY(Indicator.badge()->y() > Top(First));
        Second->setFocus();
        QTRY_VERIFY(Indicator.badge()->y() < Top(Second));
    }

    // Real keyboard layouts, Hangul/English key, composition and the native badge window.
    void nativeKeyboard_data()
    {
        QTest::addColumn<int>("kind");
        QTest::newRow("line") << 0;
        QTest::newRow("combo") << 1;
        QTest::newRow("lines") << 2;
    }
    void nativeKeyboard()
    {
        if (!qEnvironmentVariableIsSet("HC_INPUT_NATIVE_VM")) QSKIP("Requires an interactive Windows VM");
        QFETCH(int, kind);
        const auto PreviousLayout = GetKeyboardLayout(0);
        const auto RestoreLayout = qScopeGuard([&] { ActivateKeyboardLayout(PreviousLayout, 0); });
        QTemporaryDir Folder;
        const InputIndicatorSettings Settings(Folder.path(), InputIndicatorSettings::Commander);
        const auto& Indicator = Settings.Indicator();
        QWidget Window;
        Window.setWindowTitle("input indicator");
        Window.resize(480, 260);
        auto* Layout = new QVBoxLayout(&Window);
        Layout->addSpacing(40);
        auto* Line = new QLineEdit;
        auto* Combo = new QComboBox;
        Combo->setEditable(true);
        auto* Lines = new QPlainTextEdit;
        Layout->addWidget(Line);
        Layout->addWidget(Combo);
        Layout->addWidget(Lines, 1);
        QWidget* const Field = kind == 0 ? static_cast<QWidget*>(Line) : kind == 1 ? static_cast<QWidget*>(Combo->lineEdit()) : Lines;
        QWidget* const Surface = kind == 2 ? Lines->viewport() : Field;
        const auto Text = [&] { return kind == 0 ? Line->text() : kind == 1 ? Combo->currentText() : Lines->toPlainText(); };
        const QColor Hangul = InputIndicator::languageColor(InputLanguage::Hangul, false);
        const QColor Latin = InputIndicator::languageColor(InputLanguage::Latin, false);
        const auto Capture = [&](const char* Name) {
            const auto Path = qEnvironmentVariable("HC_INPUT_CAPTURE");
            if (Path.isEmpty()) return;
            QDir().mkpath(Path);
            const auto Area = Window.frameGeometry();
            Window.screen()->grabWindow(0, Area.x(), Area.y(), Area.width(), Area.height())
                .save(QDir(Path).filePath(QStringLiteral("%1-%2-%3.png").arg(QTest::currentDataTag(), Name).arg(Window.devicePixelRatioF())));
        };
        Window.show();
        const auto Shell = reinterpret_cast<HWND>(Window.winId());
        QVERIFY(ActivateTestWindow(Shell));
        Field->setFocus();
        QTRY_VERIFY(NativeFocusReaches(Field));

        const auto English = LoadKeyboardLayoutW(L"00000409", KLF_NOTELLSHELL);
        QVERIFY(English && ActivateKeyboardLayout(English, 0));
        QTest::qWait(400);
        QVERIFY(!Indicator.badge() || !Indicator.badge()->isVisible());
        QCOMPARE(Indicator.language(), InputLanguage::Unknown);

        const auto Korean = LoadKeyboardLayoutW(L"00000412", KLF_NOTELLSHELL);
        QVERIFY(Korean && ActivateKeyboardLayout(Korean, 0));
        QTRY_COMPARE(PRIMARYLANGID(LOWORD(reinterpret_cast<quintptr>(GetKeyboardLayout(0)))), LANG_KOREAN);
        const auto Key = [&](WORD Code) {
            if (GetForegroundWindow() != Shell || !NativeFocusReaches(Field)) return false;
            INPUT Events[2]{};
            Events[0].type = Events[1].type = INPUT_KEYBOARD;
            Events[0].ki.wVk = Events[1].ki.wVk = Code;
            Events[1].ki.dwFlags = KEYEVENTF_KEYUP;
            return SendInput(2, Events, sizeof(INPUT)) == 2;
        };
        QVERIFY(Key(VK_SPACE));
        QTRY_COMPARE(Text(), QStringLiteral(" "));
        QTRY_VERIFY(Indicator.language() != InputLanguage::Unknown);
        QTest::qWait(200);
        if (Indicator.language() == InputLanguage::Hangul) QVERIFY(Key(VK_HANGUL));
        QTRY_COMPARE(Indicator.language(), InputLanguage::Latin);
        QTRY_VERIFY(Indicator.badge() && Indicator.badge()->isVisible());
        QTRY_VERIFY(Count(Surface, Latin) > 0);
        QVERIFY(Key('F'));
        QTRY_COMPARE(Text(), QStringLiteral(" f"));
        Capture("latin");

        QVERIFY(Key(VK_HANGUL));
        QElapsedTimer Changed;
        Changed.start();
        QTRY_COMPARE(Indicator.language(), InputLanguage::Hangul);
        QVERIFY2(Changed.elapsed() < 500, qPrintable(QString::number(Changed.elapsed())));
        // The badge is one window above the caret. It never takes the keyboard.
        const auto Badge = reinterpret_cast<HWND>(Indicator.badge()->winId());
        QVERIFY(IsWindowVisible(Badge));
        QCOMPARE(GetForegroundWindow(), Shell);
        const auto CaretRect = Field->inputMethodQuery(Qt::ImCursorRectangle).toRect();
        const auto Caret = Field->mapToGlobal(CaretRect.topLeft());
        QVERIFY(Indicator.badge()->y() + Indicator.badge()->height() <= Caret.y() + 4);
        QVERIFY(qAbs(Indicator.badge()->x() - Caret.x()) <= CaretRect.width());
        Capture("hangul");

        // The Korean two-set keyboard composes 한 from G, K, S.
        for (const WORD Code : {WORD('G'), WORD('K'), WORD('S')}) {
            QVERIFY(Key(Code));
            QTest::qWait(60);
        }
        QCOMPARE(Indicator.language(), InputLanguage::Hangul);
        QTRY_VERIFY(Count(Surface, Hangul) > 8);
        Capture("composing");
        QVERIFY(Key(VK_SPACE));
        QTRY_COMPARE(Text(), QStringLiteral(" f한 "));
        QVERIFY(Indicator.badge()->isVisible());

        QVERIFY(Key(VK_HANGUL));
        QTRY_COMPARE(Indicator.language(), InputLanguage::Latin);
        QVERIFY(Key('F'));
        QTRY_COMPARE(Text(), QStringLiteral(" f한 f"));

        // Another window without a text field, then back.
        QWidget Other;
        Other.resize(200, 120);
        Other.show();
        QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Other.winId())));
        QTRY_VERIFY(!IsWindowVisible(Badge));
        QVERIFY(ActivateTestWindow(Shell));
        Field->setFocus();
        QTRY_VERIFY(Indicator.badge()->isVisible());
        Window.hide();
        QTRY_VERIFY(!Indicator.badge()->isVisible());
    }

    // A popup with a text field takes the keyboard itself: Windows sends the composition to the window that has the focus.
    void nativePopup_data()
    {
        QTest::addColumn<bool>("lines");
        QTest::newRow("line") << false;
        QTest::newRow("lines") << true;
    }
    void nativePopup()
    {
        if (!qEnvironmentVariableIsSet("HC_INPUT_NATIVE_VM")) QSKIP("Requires an interactive Windows VM");
        QFETCH(bool, lines);
        const auto PreviousLayout = GetKeyboardLayout(0);
        const auto RestoreLayout = qScopeGuard([&] { ActivateKeyboardLayout(PreviousLayout, 0); });
        QTemporaryDir Folder;
        const InputIndicatorSettings Settings(Folder.path(), InputIndicatorSettings::Commander);
        const auto& Indicator = Settings.Indicator();
        QWidget Window;
        Window.setWindowTitle("input popup");
        Window.resize(520, 320);
        auto* Layout = new QVBoxLayout(&Window);
        auto* First = new QLineEdit;
        auto* Second = new QLineEdit;
        Layout->addWidget(First);
        Layout->addWidget(Second);
        Layout->addStretch();
        Window.show();
        const auto Shell = reinterpret_cast<HWND>(Window.winId());
        QVERIFY(ActivateTestWindow(Shell));
        QVERIFY(QTest::qWaitForWindowActive(&Window));
        First->setFocus();
        QTRY_VERIFY(NativeFocusReaches(First));
        const auto Korean = LoadKeyboardLayoutW(L"00000412", KLF_NOTELLSHELL);
        QVERIFY(Korean && ActivateKeyboardLayout(Korean, 0));

        // How Windows hands the window its activation back.
        struct Watch final : QAbstractNativeEventFilter
        {
            HWND window_ = nullptr;
            int popups_ = 0, others_ = 0;
            bool nativeEventFilter(const QByteArray&, void* Message, qintptr*) override
            {
                const auto* Native = static_cast<MSG*>(Message);
                if (Native->hwnd == window_ && Native->message == WM_ACTIVATE && LOWORD(Native->wParam) != WA_INACTIVE)
                    ++(fm::ui::InputPopup::returnsFrom(Native->lParam) ? popups_ : others_);
                return false;
            }
        } Activation;
        Activation.window_ = Shell;
        qApp->installNativeEventFilter(&Activation);

        // Reads its fields while it closes, as the quick tag popup does to ask about a change.
        struct Closing final : QFrame
        {
            using QFrame::QFrame;
            std::function<void()> read_;
            void closeEvent(QCloseEvent* Event) override
            {
                if (read_) read_();
                QFrame::closeEvent(Event);
            }
        } Popup(&Window, Qt::Popup);
        fm::ui::InputPopup::install(&Popup);
        fm::ui::InputPopup::install(&Popup);
        QCOMPARE(Popup.findChildren<QObject*>("fm.inputPopup").size(), 1);
        auto* Rows = new QVBoxLayout(&Popup);
        auto* Line = new QLineEdit;
        auto* Lines = new QPlainTextEdit;
        Rows->addWidget(Line);
        Rows->addWidget(Lines);
        Popup.resize(260, 140);
        QWidget* const Field = lines ? static_cast<QWidget*>(Lines) : Line;
        const auto Text = [&] { return lines ? Lines->toPlainText() : Line->text(); };
        const auto Key = [&](WORD Code) {
            if (!NativeFocusReaches(Field)) return false;
            INPUT Events[2]{};
            Events[0].type = Events[1].type = INPUT_KEYBOARD;
            Events[0].ki.wVk = Events[1].ki.wVk = Code;
            Events[1].ki.dwFlags = KEYEVENTF_KEYUP;
            const bool Sent = SendInput(2, Events, sizeof(INPUT)) == 2;
            QTest::qWait(60);
            return Sent;
        };
        const auto Open = [&] {
            Popup.move(Window.mapToGlobal(QPoint(40, 150)));
            Popup.show();
            Field->setFocus();
            return QTest::qWaitFor([&] { return GetForegroundWindow() == reinterpret_cast<HWND>(Popup.winId()) && NativeFocusReaches(Field); }, 3000);
        };

        QVERIFY(Open());
        // Qt keeps the window below active: it still draws its active title and frame.
        QCOMPARE(QApplication::activePopupWidget(), &Popup);
        QVERIFY(Window.isActiveWindow());
        QVERIFY(Key(VK_SPACE));
        QTRY_COMPARE(Text(), QStringLiteral(" "));
        QTRY_VERIFY(Indicator.language() != InputLanguage::Unknown);
        QTest::qWait(200);
        if (Indicator.language() == InputLanguage::Latin) QVERIFY(Key(VK_HANGUL));
        QTRY_COMPARE(Indicator.language(), InputLanguage::Hangul);
        QTRY_VERIFY(Indicator.badge() && Indicator.badge()->isVisible());
        for (const WORD Code : {WORD('G'), WORD('K'), WORD('S'), WORD(VK_SPACE)}) QVERIFY(Key(Code));
        QTRY_COMPARE(Text(), QStringLiteral(" 한 "));

        // Escape closes it and the keys reach the field below again.
        QVERIFY(Key(VK_ESCAPE));
        QTRY_VERIFY(!Popup.isVisible());
        QTRY_COMPARE(GetForegroundWindow(), Shell);
        QTRY_VERIFY(NativeFocusReaches(First));
        QCOMPARE(QApplication::focusWidget(), First);
        QVERIFY(Window.isActiveWindow());
        QTRY_COMPARE(Activation.popups_, 1);
        QCOMPARE(Activation.others_, 0);

        // A click outside takes the syllable being composed into the field, closes the popup and reaches what is under it.
        QString Closed;
        Popup.read_ = [&] { Closed = Text(); };
        QVERIFY(Open());
        QTRY_COMPARE(Indicator.language(), InputLanguage::Hangul);
        for (const WORD Code : {WORD('G'), WORD('K'), WORD('S')}) QVERIFY(Key(Code));
        QVERIFY(!Text().endsWith(QStringLiteral("한")));
        const auto Point = Second->mapToGlobal(Second->rect().center()) * Window.devicePixelRatioF();
        QVERIFY(SetCursorPos(Point.x(), Point.y()));
        INPUT Mouse[2]{};
        Mouse[0].type = Mouse[1].type = INPUT_MOUSE;
        Mouse[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        Mouse[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        QCOMPARE(SendInput(2, Mouse, sizeof(INPUT)), UINT(2));
        QTRY_VERIFY(!Popup.isVisible());
        QVERIFY2(Closed.count(QStringLiteral("한")) == 2, qPrintable(Closed));
        QTRY_COMPARE(QApplication::focusWidget(), Second);
        QTRY_COMPARE(GetForegroundWindow(), Shell);
        QTest::qWait(200);
        QCOMPARE(QApplication::focusWidget(), Second);
        QVERIFY(NativeFocusReaches(Second));
        qApp->removeNativeEventFilter(&Activation);
    }
};

QTEST_MAIN(InputIndicatorProductTests)
#include "tstInputIndicator.moc"
