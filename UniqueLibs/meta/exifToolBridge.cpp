#include "stdafx.h"
#include "exifToolBridge.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/rawFields.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "pluginHost/restrictedProcess.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/core/tagPatch.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcExifTool,"hc.tag.ExifTool")

namespace hc::meta
{
    using plugins::WinHandle;

    struct ExifToolBridge::State {
        components::Lease tool_;
        QTemporaryDir work_;
        WinHandle process_, job_, output_;
        QFile arguments_;
        quint64 sequence_=0;

        explicit State(components::Lease Tool) : tool_(std::move(Tool)) {}
        ~State() { close(); }
        void close()
        {
            if (process_.Valid()) {
                if (arguments_.isOpen()) {
                    arguments_.write("-stay_open\nFalse\n");
                    arguments_.flush();
                }
                if (WaitForSingleObject(process_.Get(),300)!=WAIT_OBJECT_0) {
                    TerminateJobObject(job_.Get(),1);
                    WaitForSingleObject(process_.Get(),1000);
                }
            }
            process_.Reset();
            job_.Reset();
            output_.Reset();
            arguments_.close();
        }

        bool start()
        {
            if (process_.Valid()) return true;
            if (!work_.isValid() || !tool_) return false;
            arguments_.setFileName(work_.filePath("arguments.txt"));
            if (!arguments_.open(QIODevice::WriteOnly|QIODevice::Truncate)) return false;
            HANDLE Raw{};
            auto Token=plugins::RestrictedToken();
            SECURITY_ATTRIBUTES Security{};
            if (!Token.HasValue() || !plugins::restrictedSecurity(Token.Value().Get(),Security).HasValue()) return false;
            const auto FreeSecurity=qScopeGuard([&] { LocalFree(Security.lpSecurityDescriptor); });
            job_.Reset(CreateJobObjectW(nullptr,nullptr));
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
            Limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_ACTIVE_PROCESS|
                JOB_OBJECT_LIMIT_JOB_MEMORY|JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
            Limits.JobMemoryLimit=512ull<<20;
            Limits.BasicLimitInformation.ActiveProcessLimit=2;
            if (!job_.Valid() || !SetInformationJobObject(job_.Get(),JobObjectExtendedLimitInformation,&Limits,sizeof Limits)) return false;
            SECURITY_ATTRIBUTES Sa{sizeof(Sa),nullptr,TRUE};
            HANDLE Write{};
            if (!CreatePipe(&Raw,&Write,&Sa,0)) return false;
            output_.Reset(Raw);
            WinHandle Output(Write),Input(CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&Sa,OPEN_EXISTING,0,nullptr));
            if (!Input.Valid() || !SetHandleInformation(Raw,HANDLE_FLAG_INHERIT,0)) return false;
            STARTUPINFOEXW Start{};
            Start.StartupInfo.cb=sizeof Start;
            Start.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
            Start.StartupInfo.hStdInput=Input.Get();
            Start.StartupInfo.hStdError=Start.StartupInfo.hStdOutput=Write;
            SIZE_T Bytes=0;
            InitializeProcThreadAttributeList(nullptr,1,0,&Bytes);
            QByteArray Storage(Bytes,Qt::Uninitialized);
            Start.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(Storage.data());
            if (!InitializeProcThreadAttributeList(Start.lpAttributeList,1,0,&Bytes)) return false;
            const auto Clean=qScopeGuard([&] { DeleteProcThreadAttributeList(Start.lpAttributeList); });
            HANDLE Handles[]{Input.Get(),Write};
            if (!UpdateProcThreadAttribute(Start.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,Handles,sizeof Handles,nullptr,nullptr)) return false;
            const auto Exe=QDir::toNativeSeparators(tool_.executable_);
            auto Line=("\""+Exe+"\" -config \"\" -charset filename=utf8 -stay_open True -@ arguments.txt").toStdWString();
            const auto Root=qEnvironmentVariable("SystemRoot");
            const auto Folder=QDir::toNativeSeparators(work_.path());
            auto Env=(QString("PATH=")+Root+"\\System32"+QChar(0)+"SystemRoot="+Root+QChar(0)+
                "TEMP="+Folder+QChar(0)+"TMP="+Folder+QChar(0)+QChar(0)).toStdWString();
            PROCESS_INFORMATION Child{};
            if (!CreateProcessAsUserW(Token.Value().Get(),Exe.toStdWString().c_str(),Line.data(),&Security,&Security,TRUE,
                    CREATE_NO_WINDOW|CREATE_SUSPENDED|CREATE_UNICODE_ENVIRONMENT|EXTENDED_STARTUPINFO_PRESENT,
                    Env.data(),Folder.toStdWString().c_str(),&Start.StartupInfo,&Child)) return false;
            WinHandle Thread(Child.hThread);
            process_.Reset(Child.hProcess);
            if (!AssignProcessToJobObject(job_.Get(),Child.hProcess) || ResumeThread(Child.hThread)==DWORD(-1)) {
                TerminateProcess(Child.hProcess,1);
                return false;
            }
            return true;
        }

        QString execute(const QByteArray& Command,std::stop_token Stop,QDeadlineTimer Deadline)
        {
            if (!start()) { close(); return "tag-exiftool-start"; }
            const auto N=QByteArray::number(++sequence_);
            const auto Mark=QUuid::createUuid().toString(QUuid::Id128).toLatin1();
            const auto Args="-charset\nfilename=utf8\n-overwrite_original\n"+Command+"\n-echo3\n"+Mark+
                ":$" "{status}\n-execute"+N+"\n";
            if (arguments_.write(Args)!=Args.size() || !arguments_.flush()) { close(); return "tag-exiftool-input"; }
            QByteArray Received;
            while (!Stop.stop_requested() && !Deadline.hasExpired()) {
                DWORD Available{};
                if (!PeekNamedPipe(output_.Get(),nullptr,0,nullptr,&Available,nullptr)) break;
                if (!Available) {
                    if (WaitForSingleObject(process_.Get(),10)!=WAIT_TIMEOUT) break;
                    continue;
                }
                char Buffer[4096];
                DWORD Read{};
                if (!ReadFile(output_.Get(),Buffer,qMin<DWORD>(Available,sizeof Buffer),&Read,nullptr) || !Read) break;
                Received.append(Buffer,Read);
                if (Received.size()>65536) break;
                Received.replace("\r\n","\n");
                if (Received.endsWith("{ready"+N+"}\n")) {
#ifdef HC_COMPONENT_TEST
                    if (!Received.endsWith(Mark+":0\n{ready"+N+"}\n")) qWarning() << Received;
#endif
                    return Received.endsWith(Mark+":0\n{ready"+N+"}\n") ? QString() : QString("tag-exiftool-write");
                }
            }
#ifdef HC_COMPONENT_TEST
            DWORD Exit{};
            GetExitCodeProcess(process_.Get(),&Exit);
            qWarning() << "ExifTool exit" << Exit << Received;
#endif
            close();
            return Stop.stop_requested() ? "tag-write-cancelled" : Deadline.hasExpired() ? "tag-exiftool-timeout" : "tag-exiftool-protocol";
        }
    };

    ExifToolBridge::ExifToolBridge(const components::ComponentManager& Manager)
        : state_(std::make_unique<State>(Manager.Acquire())) {}
    ExifToolBridge::~ExifToolBridge()=default;

    QString ExifToolBridge::WriteCopy(void* Copy,const QString& Format,const QString& Key,const QString& Value,
        std::stop_token Stop,int TimeoutMs)
    {
        return WriteCopy(Copy,Format,{{Key,Value.isEmpty() ? tag::Values{} : tag::Values{{Value}}}},Stop,TimeoutMs);
    }

    QString ExifToolBridge::WriteCopy(void* Copy,const QString& Format,const tag::FieldMap& Fields,
        std::stop_token Stop,int TimeoutMs)
    {
        if (!state_->tool_) return "tag-exiftool-missing";
        if (!tag::writableCopy(Copy) || !QStringList{"jpg","jpeg","tif","tiff","webp","heic","heif","avif"}.contains(Format))
            return "tag-exiftool-request";
        for (auto It=Fields.cbegin();It!=Fields.cend();++It)
            if (!tag::ValidValues(It.key(),It.value())) return "tag-exiftool-request";
        auto Common=Fields;
        Common.removeIf([](auto It){ return It.key().startsWith("tag.raw."); });
        const auto Properties=tag::PhotoProperties(Common);
        if (Fields.isEmpty() || (!Common.isEmpty() && Properties.isEmpty())) return "tag-exiftool-request";
        QDeadlineTimer Deadline(TimeoutMs);
        if (TimeoutMs<=0) return "tag-exiftool-timeout";
        // ExifTool requires a path. Keep user paths and literal text out of the argument stream.
        QTemporaryDir Dir(state_->work_.filePath("edit-XXXXXX"));
        if (!Dir.isValid()) return "tag-exiftool-stage";
        const auto Name=Dir.filePath("사본."+Format);
        QFile Media(Name);
        if (!Media.open(QIODevice::NewOnly|QIODevice::WriteOnly) || !SetFilePointerEx(Copy,{},nullptr,FILE_BEGIN))
            return "tag-exiftool-stage";
        QByteArray Command;
        int Index=0;
        const auto Add=[&](const QByteArray& Field,const QStringList& Values) {
            if (Values.isEmpty()) Command+="-"+Field+"=\n";
            for (const auto& Value : Values) {
                const auto Text=Dir.filePath(QString::number(++Index)+".txt");
                const auto Bytes=Value.toUtf8();
                QFile Data(Text);
                if (Text.contains('\n') || Text.contains('\r') || !Data.open(QIODevice::NewOnly|QIODevice::WriteOnly) ||
                    Data.write(Bytes)!=Bytes.size() || !Data.flush()) return false;
                Command+="-"+Field+"<="+Text.toUtf8()+'\n';
            }
            return true;
        };
        for (auto It=Fields.cbegin();It!=Fields.cend();++It) {
            const auto Raw=tag::ParseRawId(It.key());
            if (!Raw) continue;
            if (!tag::RawIssue(Format,*Raw).isEmpty()) return "tag-exiftool-request";
            const auto& N=Raw->name_;
            QByteArray Field;
            if (Raw->scheme_=="exif") {
                if (It.value().size()>1) return "tag-exiftool-request";
                Field=Raw->namespace_=="Image" ? "IFD0:" : "ExifIFD:";
                Field+=N=="ISOSpeedRatings" ? QByteArray("ISO") : N.toLatin1();
                if (N=="Orientation" || N=="ExposureTime" || N=="FocalLength") Field+='#';
            } else if (Raw->scheme_=="xmp") Field="XMP-"+N.toLatin1();
            else return "tag-exiftool-request";
            if (!Add(Field,tag::Strings(It.value()))) return "tag-exiftool-stage";
        }
        static const QHash<QString,QByteArray> Exif{
            {"dc:description","IFD0:ImageDescription"},{"dc:rights","IFD0:Copyright"},
            {"tiff:Model","IFD0:Model"},{"tiff:Orientation","IFD0:Orientation#"},{"aux:Lens","ExifIFD:LensModel"},
            {"exif:DateTimeOriginal","ExifIFD:DateTimeOriginal"},{"exif:ExposureTime","ExifIFD:ExposureTime#"},
            {"exif:FocalLength","ExifIFD:FocalLength#"},{"exif:ISOSpeedRatings","ExifIFD:ISO"}
        };
        for (auto It=Properties.cbegin();It!=Properties.cend();++It) {
            auto Values=It.value();
            const auto Key=It.key();
            if (Key=="exif:DateTimeOriginal" && !Values.isEmpty())
                Values[0]=QDateTime::fromString(Values[0],Qt::ISODate).toString("yyyy:MM:dd HH:mm:ss");
            if (Key.startsWith("exif:GPS")) {
                const auto Coord=Key.mid(5).toLatin1();
                const auto Parts=tag::Strings(Fields.value("tag.photo.gps")).value(0).split(',');
                const auto V=Parts.value(Coord=="GPSLatitude" ? 0 : 1);
                if (!Add("GPS:"+Coord,Values.isEmpty() ? QStringList{} : QStringList{V}) ||
                    !Add("GPS:"+Coord+"Ref",Values.isEmpty() ? QStringList{} : QStringList{Values[0].right(1)}))
                    return "tag-exiftool-stage";
                if (!Values.isEmpty()) Values={V};
            }
            if (Exif.contains(Key) && !Add(Exif.value(Key),Values)) return "tag-exiftool-stage";
            const auto Xmp=Key=="exif:ISOSpeedRatings" ? QByteArray("exif:ISO") : Key.toLatin1();
            if (!Add("XMP-"+Xmp+(Key=="tiff:Orientation" ? "#" : ""),Values)) return "tag-exiftool-stage";
        }
        if (Name.contains('\n') || Name.contains('\r')) return "tag-exiftool-request";
        Command+=Name.toUtf8();
        QByteArray Buffer(1<<20,Qt::Uninitialized);
        for (;;) {
            if (Stop.stop_requested()) return "tag-write-cancelled";
            if (Deadline.hasExpired()) return "tag-exiftool-timeout";
            DWORD N{};
            if (!ReadFile(Copy,Buffer.data(),DWORD(Buffer.size()),&N,nullptr)) return "tag-exiftool-stage";
            if (!N) break;
            if (Media.write(Buffer.constData(),N)!=N) return "tag-exiftool-stage";
        }
        if (!Media.flush()) return "tag-exiftool-stage";
        Media.close();
        const auto Result=state_->execute(Command,Stop,Deadline);
        if (!Result.isEmpty()) return Result;
        if (!Media.open(QIODevice::ReadOnly) || Media.size()<=0 || !SetFilePointerEx(Copy,{},nullptr,FILE_BEGIN))
            return "tag-exiftool-result";
        while (!Media.atEnd()) {
            if (Stop.stop_requested()) return "tag-write-cancelled";
            if (Deadline.hasExpired()) return "tag-exiftool-timeout";
            const auto N=Media.read(Buffer.data(),Buffer.size());
            DWORD Written{};
            if (N<=0 || !WriteFile(Copy,Buffer.constData(),DWORD(N),&Written,nullptr) || Written!=N) return "tag-exiftool-result";
        }
        return SetEndOfFile(Copy) && FlushFileBuffers(Copy) ? QString() : QString("tag-exiftool-result");
    }
}
