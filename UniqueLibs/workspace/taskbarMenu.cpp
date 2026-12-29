#include "stdafx.h"
#include "taskbarMenu.hpp"

/// 고유 라이브러리
#include "UniqueLibs/settings/instanceRequest.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBuffer>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QPainter>
#include <QSaveFile>
#include <QScopeGuard>
#include <propkey.h>
#include <propvarutil.h>
#include <shellapi.h>
#include <wrl/client.h>

namespace hc::workspace {
namespace {
using Microsoft::WRL::ComPtr;
using Instance = hc::settings::InstanceRequest;
using Images = QVector<QImage>;
constexpr int Sizes[] = {16, 20, 24, 32};

QString quote(const QString& Value) {
    // ShellLink의 인수는 CommandLineToArgvW로 풀린다. id 안의 따옴표도 값으로 보낸다.
    QString Out = "\"";
    int Slashes = 0;
    for (const auto C : Value) {
        if (C == '\\') { ++Slashes; continue; }
        Out += QString(C == '"' ? Slashes * 2 + 1 : Slashes, '\\');
        Out += C;
        Slashes = 0;
    }
    return Out + QString(2 * Slashes, '\\') + '"';
}

QString removedWorkspace(IShellLinkW* Link) {
    std::wstring Buffer(32768, L'\0');
    if (FAILED(Link->GetArguments(Buffer.data(), int(Buffer.size())))) return {};
    int Count = 0;
    const auto Command = L"hc.exe " + Buffer;
    const auto Args = CommandLineToArgvW(Command.c_str(), &Count);
    if (!Args) return {};
    const auto Release = qScopeGuard([Args] { LocalFree(Args); });
    for (int I = 1; I < Count; ++I) {
        const auto Arg = QString::fromWCharArray(Args[I]);
        if (Arg.startsWith("--workspace=")) return Arg.mid(12);
    }
    return {};
}

HRESULT links(const TaskbarMenu::List& List, const QVector<TaskbarMenu::Link>& Entries, IObjectCollection* Objects) {
    for (const auto& Entry : Entries) {
        ComPtr<IShellLinkW> Link;
        HRESULT Result = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Link));
        if (FAILED(Result)) return Result;
        if (FAILED(Result = Link->SetPath(qUtf16Printable(List.executable_)))) return Result;
        if (FAILED(Result = Link->SetArguments(qUtf16Printable(Entry.arguments_)))) return Result;
        if (FAILED(Result = Link->SetIconLocation(qUtf16Printable(Entry.iconPath_), 0))) return Result;
        ComPtr<IPropertyStore> Properties;
        if (FAILED(Result = Link.As(&Properties))) return Result;
        PROPVARIANT Title{};
        if (FAILED(Result = InitPropVariantFromString(qUtf16Printable(Entry.title_), &Title))) return Result;
        const auto Clear = qScopeGuard([&] { PropVariantClear(&Title); });
        if (FAILED(Result = Properties->SetValue(PKEY_Title, Title))) return Result;
        if (FAILED(Result = Properties->Commit())) return Result;
        if (FAILED(Result = Objects->AddObject(Link.Get()))) return Result;
    }
    return S_OK;
}

class JumpList {
public:
    ~JumpList() { if (begun_) list_->AbortList(); }
    HRESULT Begin(unsigned& Limit, QSet<QString>& Removed) {
        HRESULT Result = CoCreateInstance(CLSID_DestinationList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&list_));
        if (FAILED(Result)) return Result;
        PWSTR AppId = nullptr;
        if (SUCCEEDED(GetCurrentProcessExplicitAppUserModelID(&AppId))) {
            Result = list_->SetAppID(AppId);
            CoTaskMemFree(AppId);
            if (FAILED(Result)) return Result;
        }
        // BeginList는 같은 거래의 GetRemovedDestinations 결과를 함께 준다.
        ComPtr<IObjectArray> Old;
        if (FAILED(Result = list_->BeginList(&Limit, IID_PPV_ARGS(&Old)))) return Result;
        begun_ = true;
        UINT Count = 0;
        if (FAILED(Result = Old->GetCount(&Count))) return Result;
        for (UINT I = 0; I < Count; ++I) {
            ComPtr<IShellLinkW> Link;
            if (SUCCEEDED(Old->GetAt(I, IID_PPV_ARGS(&Link)))) Removed.insert(removedWorkspace(Link.Get()));
        }
        return S_OK;
    }
    HRESULT Commit(const TaskbarMenu::List& List) {
        HRESULT Result;
        if (!List.destinations_.isEmpty()) {
            ComPtr<IObjectCollection> Group;
            Result = CoCreateInstance(CLSID_EnumerableObjectCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Group));
            if (FAILED(Result) || FAILED(Result = links(List, List.destinations_, Group.Get()))) return Result;
            Result = list_->AppendCategory(qUtf16Printable(List.category_), Group.Get());
            // 개인 정보 설정으로 분류가 막혀도 공통 할 일은 갱신한다.
            if (Result == E_ACCESSDENIED) qWarning() << "Workspace Jump List category disabled by privacy settings";
            else if (FAILED(Result)) return Result;
        }
        ComPtr<IObjectCollection> Tasks;
        Result = CoCreateInstance(CLSID_EnumerableObjectCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Tasks));
        if (FAILED(Result) || FAILED(Result = links(List, List.tasks_, Tasks.Get()))) return Result;
        if (FAILED(Result = list_->AddUserTasks(Tasks.Get()))) return Result;
        Result = list_->CommitList();
        if (SUCCEEDED(Result)) begun_ = false;
        return Result;
    }
private:
    ComPtr<ICustomDestinationList> list_;
    bool begun_ = false;
};

// 셸의 배경색은 HC의 테마와 다를 수 있다. 그림 모양에 어두운 선과 밝은 외곽을 함께 남긴다.
QImage outlined(const QImage& Source, int Size) {
    const auto Mask = Source.scaled(Size, Size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32);
    QImage Result(Size, Size, QImage::Format_ARGB32);
    Result.fill(Qt::transparent);
    for (int Y = 0; Y < Size; ++Y) for (int X = 0; X < Size; ++X) {
        const auto Alpha = qAlpha(Mask.pixel(X, Y));
        int Edge = Alpha;
        for (const auto& Offset : {QPoint(-1, 0), QPoint(1, 0), QPoint(0, -1), QPoint(0, 1)}) {
            const auto At = QPoint(X, Y) + Offset;
            if (Mask.valid(At)) Edge = qMax(Edge, qAlpha(Mask.pixel(At)));
        }
        if (!Edge) continue;
        const int Gray = 255 - 255 * Alpha / Edge;
        Result.setPixel(X, Y, qRgba(Gray, Gray, Gray, Edge));
    }
    return Result;
}

Images taskIcon(bool Close) {
    Images Result;
    for (const int Size : Sizes) {
        QImage Image(Size, Size, QImage::Format_ARGB32_Premultiplied);
        Image.fill(Qt::transparent);
        QPainter Painter(&Image);
        Painter.setRenderHint(QPainter::Antialiasing);
        Painter.scale(Size / 16., Size / 16.);
        if (Close) {
            Painter.drawLine(QLineF(4, 4, 12, 12));
            Painter.drawLine(QLineF(4, 12, 12, 4));
        } else {
            Painter.drawPolyline(QPolygonF{{6.5, 3.5}, {2.5, 3.5}, {2.5, 12.5}, {11.5, 12.5}, {11.5, 9}});
            Painter.drawPolyline(QPolygonF{{9, 2.5}, {13.5, 2.5}, {13.5, 7}});
            Painter.drawLine(QLineF(13.5, 2.5, 7.5, 8.5));
        }
        Painter.end();
        Result.append(std::move(Image));
    }
    return Result;
}

// Windows의 ICO 머리 뒤에 크기별 PNG를 넣는다. Qt의 단일 이미지 ICO 저장은 한 크기만 남긴다.
QByteArray iconBytes(const Images& Pictures) {
    if (Pictures.size() != std::size(Sizes)) return {};
    QByteArray Bytes, Payload;
    QDataStream Out(&Bytes, QIODevice::WriteOnly);
    Out.setByteOrder(QDataStream::LittleEndian);
    Out << quint16(0) << quint16(1) << quint16(Pictures.size());
    for (int I = 0; I < Pictures.size(); ++I) {
        const auto Size = Sizes[I];
        QBuffer Png;
        if (Pictures[I].isNull() || !Png.open(QIODevice::WriteOnly) || !outlined(Pictures[I], Size).save(&Png, "PNG")) return {};
        Out << quint8(Size) << quint8(Size) << quint16(0) << quint16(1) << quint16(32)
            << quint32(Png.size()) << quint32(6 + Pictures.size() * 16 + Payload.size());
        Payload.append(Png.data());
    }
    return Bytes + Payload;
}

class IconCache {
public:
    explicit IconCache(const QString& Profile) : dir_(QDir(Profile).filePath("cache/taskbar")) {}
    QString Save(const Images& Pictures) {
        const auto Bytes = iconBytes(Pictures);
        if (Bytes.isEmpty() || !dir_.mkpath(".")) return {};
        const auto Name = "hc-" + QString::fromLatin1(QCryptographicHash::hash(Bytes, QCryptographicHash::Sha256).toHex()) + ".ico";
        used_.insert(Name);
        const auto Path = QDir::toNativeSeparators(dir_.absoluteFilePath(Name));
        QFile Existing(Path);
        if (Existing.open(QIODevice::ReadOnly) && Existing.read(Bytes.size() + 1) == Bytes) return Path;
        Existing.close();
        QSaveFile File(Path);
        if (!File.open(QIODevice::WriteOnly) || File.write(Bytes) != Bytes.size() || !File.commit()) return {};
        return Path;
    }
    void Clean() {
        // 직전 목록이 참조하는 파일은 새 거래가 성공할 때까지 지우지 않는다.
        const QRegularExpression Owned("^hc-[0-9a-f]{64}\\.ico$");
        for (const auto& Name : dir_.entryList({"hc-*.ico"}, QDir::Files | QDir::NoSymLinks)) {
            if (!used_.contains(Name) && Owned.match(Name).hasMatch() && !dir_.remove(Name))
                qWarning() << "Workspace Jump List icon cleanup failed";
        }
    }
private:
    QDir dir_;
    QSet<QString> used_;
};

bool publish(const QString& Profile, const QString& Executable, bool Single,
             const QVector<TaskbarMenu::Item>& Items, const QHash<QString, Images>& Icons, const TaskbarMenu::Writer& Write) {
    const auto Init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(Init)) return false;
    const auto Leave = qScopeGuard([] { CoUninitialize(); });
    JumpList Shell;
    unsigned Limit = UINT_MAX;
    QSet<QString> Removed;
    if (!Write) {
        const auto Result = Shell.Begin(Limit, Removed);
        if (FAILED(Result)) {
            qWarning() << "Workspace Jump List BeginList failed" << Qt::hex << Result;
            return false;
        }
    }
    IconCache Cache(Profile);
    TaskbarMenu::List List;
    List.executable_ = QDir::toNativeSeparators(Executable);
    List.category_ = QCoreApplication::translate("TaskbarMenu", "워크스페이스");
    const auto Config = " " + quote("--config-dir=" + Profile);
    QHash<QString, QString> Files;
    const auto Selected = TaskbarMenu::Select(Items, Limit, Removed);
    for (const auto& Item : Selected) {
        if (!Files.contains(Item.icon_)) Files.insert(Item.icon_, Cache.Save(Icons.value(Item.icon_)));
        const auto Path = Files.value(Item.icon_);
        if (Path.isEmpty()) return false;
        const auto Title = Item.visible_ ? QCoreApplication::translate("TaskbarMenu", "%1 (떠 있음)").arg(Item.name_) : Item.name_;
        List.destinations_.append({Title, quote("--workspace=" + Item.id_) + Config, Path});
    }
    List.tasks_.append({QCoreApplication::translate("TaskbarMenu", "새 창"), "--new-window" + Config, Cache.Save(taskIcon(false))});
    // 별도 프로세스 모드에서는 종료 요청을 받을 유일한 창이 없다.
    if (Single) List.tasks_.append({QCoreApplication::translate("TaskbarMenu", "모든 창 닫고 끝내기"),
                                    "--quit" + Config, Cache.Save(taskIcon(true))});
    for (const auto& Task : std::as_const(List.tasks_)) if (Task.iconPath_.isEmpty()) return false;
    if (Write) {
        if (!Write(List)) return false;
    } else {
        const auto Result = Shell.Commit(List);
        if (FAILED(Result)) {
            qWarning() << "Workspace Jump List commit failed" << Qt::hex << Result;
            return false;
        }
    }
    Cache.Clean();
    return true;
}
}

QVector<TaskbarMenu::Item> TaskbarMenu::Select(const QVector<Item>& Items, unsigned Limit, const QSet<QString>& Removed) {
    QVector<Item> Result;
    auto Seen = Removed;
    for (const auto& Entry : Items) {
        if (Result.size() >= Limit) break;
        if (!Instance::ValidWorkspace(Entry.id_) || Seen.contains(Entry.id_) ||
            Entry.name_.trimmed().isEmpty() || Entry.name_.contains(QChar::Null)) continue;
        Seen.insert(Entry.id_);
        Result.append(Entry);
    }
    return Result;
}

bool TaskbarMenu::ShiftClick(const QStringList& Arguments) {
    const bool Shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    STARTUPINFOW Startup{};
    GetStartupInfoW(&Startup);
    // Windows 8부터 작업 표시줄에서 실행하면 표준 출력 자리에 해당 모니터 손잡이가 온다.
    MONITORINFO Monitor{sizeof(MONITORINFO)};
    const bool Taskbar = Startup.hStdOutput && GetMonitorInfoW(reinterpret_cast<HMONITOR>(Startup.hStdOutput), &Monitor);
    return Instance::ShiftNewWindow(Arguments, Shift, Taskbar);
}

TaskbarMenu::TaskbarMenu(QString Profile, bool SingleInstance, Icon Render, QObject* Parent, Writer Write)
    : QObject(Parent), profile_(std::move(Profile)), single_(SingleInstance), render_(std::move(Render)),
      write_(std::move(Write)) {
    timer_.setSingleShot(true);
    timer_.setInterval(300);
    connect(&timer_, &QTimer::timeout, this, &TaskbarMenu::submit);
}

TaskbarMenu::~TaskbarMenu() {
    Flush();
    if (!worker_) return;
    thread_.quit();
    thread_.wait();
}

void TaskbarMenu::Update(const QVector<Item>& Items) {
    if (pending_ && *pending_ == Items) return;
    if (sent_ && *sent_ == Items) {
        pending_.reset();
        timer_.stop();
        return;
    }
    pending_ = Items;
    timer_.start();
}

void TaskbarMenu::submit() {
    if (!pending_) return;
    timer_.stop();
    sent_ = std::move(*pending_);
    pending_.reset();
    // QPixmap은 GUI 스레드에서만 다룬다. 작업 스레드에는 고정된 크기의 QImage 사본만 보낸다.
    QHash<QString, Images> Needed;
    for (const auto& Entry : std::as_const(*sent_)) {
        if (Needed.contains(Entry.icon_)) continue;
        auto Pictures = icons_.value(Entry.icon_);
        if (Pictures.isEmpty() && render_) {
            for (int Size : Sizes) Pictures.append(render_(Entry.icon_, Size));
        }
        Needed.insert(Entry.icon_, Pictures);
    }
    icons_ = std::move(Needed);
    // 첫 화면을 그리는 동안에는 점프 목록을 쓰는 스레드도 필요 없다.
    if (!worker_) {
        worker_ = new QObject;
        worker_->moveToThread(&thread_);
        connect(&thread_, &QThread::finished, worker_, &QObject::deleteLater);
        thread_.start(QThread::LowPriority);
    }
    waiting_ = true;
    QMetaObject::invokeMethod(worker_, [this, Items = *sent_, Icons = icons_, Executable = QCoreApplication::applicationFilePath()] {
        saved_ = QDir::isAbsolutePath(profile_) && publish(profile_, Executable, single_, Items, Icons, write_);
        if (!saved_) qWarning() << "Workspace Jump List update failed";
    }, Qt::QueuedConnection);
}

bool TaskbarMenu::Flush() {
    submit();
    if (!waiting_) return saved_;
    bool Result = false;
    QMetaObject::invokeMethod(worker_, [this, &Result] { Result = saved_; }, Qt::BlockingQueuedConnection);
    waiting_ = false;
    return Result;
}
}
