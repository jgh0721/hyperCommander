#pragma once

/// 모듈
#include "panelLocation.hpp"

/// 고유 라이브러리
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/settings/appSettings.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/storage/computers.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QHostAddress>

namespace hc::remote::panel
{
    // 화면에 보일 상대 하나. 이름이 비어 있으면 등록에서 사라진 연결이다.
    struct Remote
    {
        QString name_, address_, host_;
        int port_ = 22;
        bool peer_ = false, ask_ = false;
    };

    inline Remote Describe(const QString &Id, const QJsonObject &Profiles)
    {
        if (const auto Item = Profile(Profiles, Id); !Item.isEmpty())
        {
            Remote R{Item["name"].toString(), Item["user"].toString() + '@' + Item["host"].toString(), Item["host"].toString(),
                     Item["port"].toInt(22), false, Item["remember"].toObject()["password"] == "ask"};
            if (R.port_ != 22)
                R.address_ += ':' + QString::number(R.port_);
            return R;
        }
        for (const auto &Pc : peer::Computers(settings::Paths().directory_))
            if (Pc.id_ == Id)
                return {Pc.name_, Pc.host_ + ':' + QString::number(Pc.port_), Pc.host_, Pc.port_, true};
        return {};
    }

    // 명령 줄 앞에 보일 위치. 서버는 '사용자@서버:/경로$', 다른 PC는 'PC 이름 D:\\폴더'.
    inline QString Prompt(const Location &At, const QJsonObject &Profiles)
    {
        const auto Item = Profile(Profiles, Id(At));
        const auto To = Describe(Id(At), Profiles);
        const auto Text = Display(At, To.name_, Charset(Item), true);
        if (To.peer_)
            return Text.endsWith(':') ? Text + '\\' : Text;
        // 도메인은 셸 프롬프트처럼 뺀다. 숫자 주소는 그대로 둔다.
        const auto Host = QHostAddress(To.host_).isNull() ? To.host_.section('.', 0, 0) : To.host_;
        return Item["user"].toString() + '@' + Host + Text.mid(To.name_.size()) + '$';
    }

    // 다시 연결하면 이어질 수 있는 실패.
    inline bool Dropped(const QString &Code)
    {
        return Code.startsWith("link.") || Code == "peer.lost" || Code == "peer.offline" || Code == "stream.stale";
    }

    struct Failure
    {
        QString title_, description_, details_;
        bool settings_ = true;
    };

    // 원인과 다음에 할 일을 사람이 읽는 말로 바꾼다. 코드는 세부 정보에만 남긴다.
    inline Failure Explain(const QString &Code, const Remote &To)
    {
        Failure F{QObject::tr("%1에 연결하지 못했습니다").arg(To.name_), {}, Code, !To.peer_};
        if (To.name_.isEmpty() || Code == "name.invalid" || Code == "peer.unknown")
        {
            F.title_ = QObject::tr("등록되지 않은 연결입니다");
            F.description_ = QObject::tr("연결 관리에서 삭제했거나 다른 PC에서 만든 위치입니다.");
        }
        else if (Code == "stopped")
        {
            F.title_ = QObject::tr("%1에 연결하지 않았습니다").arg(To.name_);
            F.description_ = QObject::tr("다시 연결을 멈췄습니다.");
            F.details_.clear();
        }
        else if (Code == "archive.failed")
        {
            F.title_ = QObject::tr("압축 파일을 열지 못했습니다");
            F.description_ = QObject::tr("파일이 옮겨졌거나 손상되었거나, 지원하지 않는 형식일 수 있습니다.");
            F.settings_ = false;
        }
        else if (Code == "auth.rejected")
            F.description_ = QObject::tr("사용자 이름이나 비밀번호, 키가 맞지 않습니다.");
        else if (Code == "host.changed")
            F.description_ = QObject::tr("서버의 지문이 저장한 것과 다릅니다.\n서버를 새로 설치했는지 확인한 뒤 연결 설정에서 저장한 지문을 지우세요.");
        else if (Code == "host.revoked")
            F.description_ = QObject::tr("이 서버의 키는 더 이상 쓰지 않도록 등록되어 있습니다.");
        else if (Code == "save.denied")
            F.description_ = QObject::tr("이 PC에 연결 정보를 저장할 수 없습니다. 설정 폴더의 권한을 확인하세요.");
        else if (Code == "permission.unsupported" || Code == "protocol.version")
            F.description_ = To.peer_ ? QObject::tr("%1의 HyperCommander가 이 기능을 지원하지 않습니다. 양쪽을 최신 버전으로 맞추세요.").arg(To.name_)
                                      : QObject::tr("SSH 연결 파일을 읽지 못했습니다. HyperCommander를 다시 설치하세요.");
        else if (Code == "peer.version")
            F.description_ = QObject::tr("양쪽 HyperCommander의 버전이 맞지 않습니다. 최신 버전으로 맞추세요.");
        else if (Code == "peer.refused")
            F.description_ = QObject::tr("%1에서 같은 네트워크의 접속만 받고 있습니다.\n설정 › 접속 허용에서 ‘인터넷에서 접속 허용’을 켜세요.").arg(To.name_);
        else if (Code == "peer.revoked")
            F.description_ = QObject::tr("%1에서 이 PC의 등록을 해제했습니다. PC 추가를 다시 하세요.").arg(To.name_);
        else if (Code == "peer.key-changed")
            F.description_ = QObject::tr("%1의 지문이 등록한 것과 다릅니다. 같은 PC인지 확인한 뒤 PC 추가를 다시 하세요.").arg(To.name_);
        else if (To.peer_)
            F.description_ = QObject::tr("%1이 켜져 있고 HyperCommander가 실행 중인지 확인하세요.").arg(To.name_);
        else
            F.description_ = QObject::tr("%1 %2번 포트에서 응답하지 않습니다.\n서버가 켜져 있는지, VPN에 연결되어 있는지 확인하세요.")
                                 .arg(hc::ui::WithSubject(To.host_)).arg(To.port_);
        return F;
    }

    // 연결은 살아 있고 폴더나 압축 파일 하나를 열지 못했을 때의 화면.
    inline hc::ui::ErrorScreen FolderScreen(const storage::Error &Error, const QString &Path, bool File, const QJsonObject &Profiles)
    {
        using storage::ErrorCategory;
        const auto At = ParsePath(Path);
        const auto Name = At ? LastSegment(*At, Profiles) : Path;
        const auto To = Describe(At ? Id(*At) : QString(), Profiles);
        const auto User = Profile(Profiles, At ? Id(*At) : QString())["user"].toString();
        const auto Shown = At ? Label(*At, Profiles) : Path;
        hc::ui::ErrorScreen S;
        S.kind_ = hc::ui::DescribeError(Error).kind_;
        S.impact_ = File ? QObject::tr("파일은 바꾸지 않았고 이 폴더에 머뭅니다.") : QObject::tr("바뀐 파일은 없습니다.");
        if (Error.category_ == ErrorCategory::Cancelled)
        {
            S.kind_ = hc::ui::ErrorKind::Cancelled;
            S.title_ = QObject::tr("%1 목록 조회를 취소했습니다").arg(Name);
            const bool Password = File && Error.code_ == "archive-password-cancelled";
            S.description_ = Password ? QObject::tr("비밀번호를 입력하지 않았습니다.") : QObject::tr("폴더 목록 조회를 취소했습니다.");
            S.hint_ = Password ? QObject::tr("다시 시도를 누르면 비밀번호를 다시 묻습니다.") : QObject::tr("다시 시도를 누르면 같은 폴더를 다시 조회합니다.");
        }
        else if (File && (Error.code_ == "archive-password-required" || Error.code_ == "archive-password-attempts"))
        {
            S.kind_ = hc::ui::ErrorKind::AccessDenied;
            S.icon_ = hc::ui::ErrorScreenIcon::Locked;
            S.title_ = QObject::tr("%1 열 수 없습니다").arg(hc::ui::WithObject(Name));
            S.description_ = Error.code_ == "archive-password-attempts" ? QObject::tr("비밀번호가 맞지 않습니다.")
                                                                         : QObject::tr("파일 이름까지 암호화한 압축 파일이라 비밀번호가 있어야 목록을 볼 수 있습니다.");
            S.hint_ = QObject::tr("다시 시도를 누르면 비밀번호를 묻습니다.");
        }
        else if (Error.category_ == ErrorCategory::AccessDenied)
        {
            S.kind_ = hc::ui::ErrorKind::AccessDenied;
            S.icon_ = hc::ui::ErrorScreenIcon::Locked;
            S.title_ = QObject::tr("%1에 접근할 권한이 없습니다").arg(Name);
            S.description_ = To.peer_ ? QObject::tr("%1에서 이 폴더를 열 권한이 없습니다.").arg(To.name_)
                                      : QObject::tr("%1 사용자에게 이 폴더를 열 권한이 없습니다.").arg(User);
            S.impact_ = QObject::tr("바뀐 것은 없습니다.");
        }
        else if (Error.category_ == ErrorCategory::NotFound)
        {
            S.kind_ = hc::ui::ErrorKind::NotFound;
            S.icon_ = File ? hc::ui::ErrorScreenIcon::MissingFile : hc::ui::ErrorScreenIcon::MissingFolder;
            S.title_ = QObject::tr("%1 찾을 수 없습니다").arg(hc::ui::WithObject(Name));
            S.description_ = File ? QObject::tr("%1에 이 파일이 없습니다.").arg(To.name_) : QObject::tr("%1에 이 폴더가 없습니다.").arg(To.name_);
            S.hint_ = QObject::tr("이동 · 삭제되었거나 이름이 바뀌었을 수 있습니다.");
        }
        else if (Error.category_ == ErrorCategory::BudgetExceeded)
        {
            S.kind_ = hc::ui::ErrorKind::LimitExceeded;
            S.title_ = QObject::tr("%1 목록이 조회 한도를 넘었습니다").arg(Name);
            S.description_ = QObject::tr("폴더 목록이 조회 한도를 초과했습니다.");
            S.hint_ = QObject::tr("필요한 하위 폴더의 경로를 직접 입력해 여세요.");
        }
        else if (File)
        {
            S.icon_ = hc::ui::ErrorScreenIcon::BrokenFile;
            S.title_ = QObject::tr("%1 열 수 없습니다").arg(hc::ui::WithObject(Name));
            S.description_ = QObject::tr("압축 파일의 목록을 읽지 못했습니다.");
            S.hint_ = QObject::tr("파일이 손상되었거나 지원하지 않는 형식일 수 있습니다.");
        }
        else
        {
            S.title_ = QObject::tr("%1 목록을 읽지 못했습니다").arg(Name);
            S.description_ = QObject::tr("%1에서 폴더 목록을 보내지 못했습니다.").arg(To.name_);
            S.hint_ = QObject::tr("다시 시도해도 같으면 연결을 끊었다가 다시 연결하세요.");
        }
        S.details_ = QObject::tr("경로: %1").arg(Shown) + '\n' + hc::ui::DescribeError(Error).Text();
        return S;
    }
} // namespace hc::remote::panel
