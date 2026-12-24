#include "stdafx.h"
#include "lookupClient.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "UniqueLibs/meta/tagCredentials.hpp"
#include "commonLibs/meta/metaStore.hpp"
#include <QCryptographicHash>
#include <QDir>
#include <QSaveFile>
#include <QNetworkReply>
#include <QNetworkProxy>
#include <QJsonDocument>
#include <QUrlQuery>
#include <QRandomGenerator>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QUuid>
#include <QCoreApplication>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcLookupClient, "hc.tag.online.lookupClient")

namespace hc::tag::online
{
    namespace {
        QString hash(const QByteArray& Data) { return QString::fromLatin1(QCryptographicHash::hash(Data,QCryptographicHash::Sha256).toHex()); }
        // The message, or null when the reply is not a failure.
        std::optional<QString> kmasFailure(const QJsonDocument& Json)
        {
            const auto Result=Json.object()["result"].toObject();
            if (Result["resultState"].toString().compare("error",Qt::CaseInsensitive)) return {};
            return Result["resultMessage"].toString().simplified();
        }
        bool valid(const QByteArray& Data,const Query& Q)
        {
            if (Q.image_) return Data.startsWith("\xff\xd8\xff") || Data.startsWith("\x89PNG\r\n\x1a\n");
            const auto Json=QJsonDocument::fromJson(Data);
            // KMAS reports a failure with the code 200.
            if (Q.service_==Service::KMAS && kmasFailure(Json)) return false;
            if (Q.service_==Service::LRCLIB && Q.path_.startsWith("/api/search?")) return Json.isArray();
            return Json.isObject();
        }
        bool eligible(const Query& Q)
        {
            return Q.service_!=Service::Plex && !Q.login_ && !Q.image_ && Q.days_>0 && Q.post_.isEmpty();
        }
    }

    LookupClient* LookupClient::Shared(const QString& Config)
    {
        static QPointer<LookupClient> Client;
        if (!Client || Client->config_!=Config) {
            if (Client) Client->deleteLater();
            Client=new LookupClient(Config,QCoreApplication::instance());
        }
        return Client;
    }

    LookupClient::LookupClient(QString Config,QObject* Parent) : QObject(Parent),config_(std::move(Config))
    {
        timer_.start();
        for (const auto& P : Policies()) {
            if (!P.built_) continue;
            enabled_.append(P.id_);
            const auto BuiltIn=BuiltInAppKey(P.id_);
            if (!BuiltIn.isEmpty()) builtIn_.insert(P.id_,BuiltIn);
        }
        loadCredentials();
    }

    void LookupClient::loadCredentials()
    {
        keys_.clear();
        appKeys_.clear();
        for (auto Id : enabled_) {
            if (!Rules(Id).credential_) continue;
            for (auto Kind : {Credential::User,Credential::Application}) {
                const bool App=Kind==Credential::Application;
                if (App && !RequiresAppKey(Id)) continue;
                QFile File(keyPath(Id,Kind));
                if (!File.open(QIODevice::ReadOnly)) continue;
                const auto Value=meta::TagCredentials::Reveal(Rules(Id).name_,App ? "application" : "current",File.read(131073));
                if (Value) (App ? appKeys_ : keys_).insert(Id,*Value);
            }
        }
    }

#ifdef QT_TESTLIB_LIB
    void LookupClient::Fixture(quint16 Port,QList<Service> Enabled,QHash<Service,QByteArray> BuiltIn)
    {
        if (!Port || !active_.isEmpty()) return;
        local_=Port;
        enabled_=std::move(Enabled);
        builtIn_=std::move(BuiltIn);
        revoked_.clear();
        rejected_.clear();
        loadCredentials();
        manager_.setProxy(QNetworkProxy::NoProxy);
    }
#endif
    qint64 LookupClient::now() const
    {
        return QDateTime::currentSecsSinceEpoch()
#ifdef QT_TESTLIB_LIB
            +offset_
#endif
        ;
    }

    QString LookupClient::keyPath(Service Id,Credential Kind) const
    {
        return QDir(config_).filePath("meta/credentials/"+QString::number(int(Id))+
            (Kind==Credential::Application ? ".app.bin" : ".bin"));
    }
    QString LookupClient::ClientId() const
    {
        const auto Path=QDir(config_).filePath("meta/credentials/client-id");
        QFile File(Path);
        if (File.open(QIODevice::ReadOnly)) {
            const auto Id=QUuid::fromString(QString::fromLatin1(File.read(64)));
            if (!Id.isNull()) return Id.toString(QUuid::WithoutBraces);
        }
        const auto Id=QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (QDir().mkpath(QFileInfo(Path).absolutePath()) && File.open(QIODevice::NewOnly|QIODevice::WriteOnly) &&
            File.write(Id.toLatin1())==Id.size()) return Id;
        return {};
    }
    bool LookupClient::Available(Service Id) const { return enabled_.contains(Id); }
    bool LookupClient::Connected(Service Id) const
    {
        return Available(Id) && !revoked_.contains(Id) && (!Rules(Id).credential_ || !Key(Id).isEmpty()) &&
            !NeedsAppKey(Id);
    }
    void LookupClient::invalidate(Service Id)
    {
        for (const auto& Item : active_.values()) if (Item->query_.service_==Id) Cancel(Item->ticket_);
    }
    bool LookupClient::storeCredential(Service Id,Credential Kind,const QByteArray& Value)
    {
        if (!Available(Id) || !Rules(Id).credential_ || Value.trimmed().isEmpty() || Value.size()>4096 ||
            Value.contains('\r') || Value.contains('\n') || Value.contains('\0')) return false;
        const auto Bytes=meta::TagCredentials::Protect(Rules(Id).name_,Kind==Credential::Application ? "application" : "current",Value);
        QSaveFile Out(keyPath(Id,Kind));
        return !Bytes.isEmpty() && QDir().mkpath(QFileInfo(Out.fileName()).absolutePath()) &&
            Out.open(QIODevice::WriteOnly) && Out.write(Bytes)==Bytes.size() && Out.commit();
    }
    QByteArray LookupClient::AppKey(Service Id) const
    {
        return builtIn_.value(Id,appKeys_.value(Id));
    }
    bool LookupClient::SetAppKey(Service Id,const QByteArray& Key)
    {
        if (!Available(Id) || !RequiresAppKey(Id) || HasBuiltInAppKey(Id)) return false;
        if (Key.isEmpty()) {
            const auto Path=keyPath(Id,Credential::Application);
            if (QFileInfo::exists(Path) && !QFile::remove(Path)) return false;
            appKeys_.remove(Id);
        } else {
            if (!storeCredential(Id,Credential::Application,Key)) return false;
            appKeys_[Id]=Key;
        }
        invalidate(Id);
        rejected_.remove(Id);
        emit accountChanged();
        return true;
    }
    bool LookupClient::SetKey(Service Id,const QByteArray& Key)
    {
        if (!storeCredential(Id,Credential::User,Key)) return false;
        invalidate(Id);
        revoked_.remove(Id);
        if (HasBuiltInAppKey(Id)) rejected_.remove(Id);
        keys_[Id]=Key;
        emit accountChanged();
        return true;
    }
    void LookupClient::Suspend(Service Id)
    {
        invalidate(Id);
        revoked_.insert(Id);
        emit accountChanged();
    }
    bool LookupClient::Disconnect(Service Id)
    {
        invalidate(Id);
        keys_.remove(Id);
        revoked_.insert(Id);
        emit accountChanged();
        return !QFileInfo::exists(keyPath(Id)) || QFile::remove(keyPath(Id));
    }
    void LookupClient::Cancel(quint64 Ticket)
    {
        const auto Item=active_.take(Ticket);
        if (!Item) return;
        const auto Id=Item->query_.service_;
        QObject::disconnect(Item->destroyed_);
        pending_[Id].removeOne(Item);
        if (Item->reply_) Item->reply_->abort();
        QTimer::singleShot(0,this,[this,Id]{pump(Id);});
    }
    void LookupClient::CancelAll(QObject* Owner)
    {
        for (const auto& Item : active_.values()) if (Item->owner_==Owner) Cancel(Item->ticket_);
    }

    quint64 LookupClient::Request(Query Input,QObject* Owner,Handler Done)
    {
        const auto Id=Input.service_;
        auto Item=std::make_shared<Job>();
        Item->ticket_=++serial_;
        Item->owner_=Owner;
        Item->done_=std::move(Done);
        Item->query_=Input;
        Item->account_=hash(RequiresAppKey(Id) ? AppKey(Id)+'\0'+Key(Id) : Key(Id));
        Item->digest_=hash(Input.path_.toUtf8());
        Item->url_=QUrl("https://"+Rules(Id).host_+"/").resolved(QUrl(Input.path_));
        if (!(Input.image_ ? AllowedImageHost(Id,Item->url_) : AllowedHost(Id,Item->url_))) Item->url_.clear();
        if (local_ && Item->url_.isValid()) {
            Item->url_.setScheme("http");
            Item->url_.setHost("127.0.0.1");
            Item->url_.setPort(local_);
        }
        active_.insert(serial_,Item);
        pending_[Id].enqueue(Item);
        Item->destroyed_=connect(Owner,&QObject::destroyed,this,[this,Ticket=serial_]{Cancel(Ticket);});
        if (pending_[Id].size()==1) QTimer::singleShot(0,this,[this,Id]{pump(Id);});
        return serial_;
    }

    void LookupClient::finish(const Task& Item,Reply Result)
    {
        if (!active_.remove(Item->ticket_)) return;
        const auto Id=Item->query_.service_;
        QObject::disconnect(Item->destroyed_);
        pending_[Id].removeOne(Item);
        QTimer::singleShot(0,this,[this,Id]{pump(Id);});
        if (Item->owner_) Item->done_(std::move(Result));
    }

    void LookupClient::pump(Service Id)
    {
        if (pending_[Id].isEmpty()) return;
        const auto Item=pending_[Id].head();
        if (Item->reply_ || Item->busy_) return;
        const auto& Q=Item->query_;
        if (!Item->owner_) return Cancel(Item->ticket_);
        if (!Available(Id)) return finish(Item,{{},"tag-online-disabled"});
        if (Q.lang_.size()>20 || Q.lang_.contains('\n') || Q.lang_.contains('\r') || !Item->url_.isValid()) return finish(Item,{{},"tag-online-address"});
        if (!Connected(Id) && !Q.login_) return finish(Item,{{},"tag-online-reconnect"});
        if (!Item->checked_ && eligible(Q)) {
            Item->checked_=Item->busy_=true;
            auto* Read=new QFutureWatcher<QByteArray>(this);
            connect(Read,&QFutureWatcherBase::finished,this,[this,Read,Item,Id]{
                Read->deleteLater();
                if (!active_.contains(Item->ticket_)) return;
                Item->busy_=false;
                const auto Data=Read->result();
                if (!Data.isEmpty() && valid(Data,Item->query_)) return finish(Item,{Data,{},true});
                pump(Id);
            });
            Read->setFuture(QtConcurrent::run([Path=config_,At=now(),Id,Lang=Q.lang_,Account=Item->account_,Digest=Item->digest_] {
                return meta::SqliteMetaStore(Path+"/meta/meta.db",{}).Lookup(Rules(Id).name_,Account,Lang,Digest,At);
            }));
            return;
        }
        const auto Delay=next_.value(Id)-timer_.elapsed();
        if (Delay>0) {
            Item->busy_=true;
            QTimer::singleShot(int(Delay),Qt::PreciseTimer,this,[this,Id,Ticket=Item->ticket_] {
                if (const auto Pending=active_.value(Ticket)) {
                    Pending->busy_=false;
                    pump(Id);
                }
            });
            emit requestDelay(Item->owner_,int(Delay));
            return;
        }
        send(Item);
    }

    void LookupClient::send(const Task& Item)
    {
        const auto& Q=Item->query_;
        const auto Id=Q.service_;
        const auto& P=Rules(Id);
        next_[Id]=timer_.elapsed()+P.interval_;
        auto Url=Item->url_;
        // Artwork CDNs must not receive the Plex account headers.
        const bool PublicImage=Id==Service::Plex && Q.image_ && !AllowedHost(Id,QUrl(Q.path_));
        const bool Auth=!PublicImage && !Item->redirects_ && (local_ || Url.host()==P.host_ || Id==Service::Plex);
        if (Auth && Id==Service::KMDb) {
            QUrlQuery Params(Url);
            Params.addQueryItem("ServiceKey",QString::fromLatin1(QUrl::toPercentEncoding(QString::fromUtf8(Key(Id)))));
            Url.setQuery(Params);
        }
        if (Auth && Id==Service::KMAS && !Q.image_) {
            QUrlQuery Params(Url);
            Params.addQueryItem("prvKey",QString::fromLatin1(QUrl::toPercentEncoding(QString::fromUtf8(Key(Id)))));
            Url.setQuery(Params);
        }
        QNetworkRequest R(Url);
        R.setTransferTimeout(15000);
        R.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        for (auto Attribute : {QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::CookieSaveControlAttribute,
                               QNetworkRequest::AuthenticationReuseAttribute}) R.setAttribute(Attribute,QNetworkRequest::Manual);
        R.setRawHeader("User-Agent",Agent());
        R.setRawHeader("Accept",Q.image_ ? "image/jpeg, image/png" : "application/json");
        R.setRawHeader("Accept-Language",Q.lang_.toLatin1());
        if (Auth) {
            if (Id==Service::Discogs) R.setRawHeader("Authorization","Discogs token="+Key(Id));
            if (Id==Service::YES24 && !Q.image_) R.setRawHeader("X-Api-Key",Key(Id));
            if (Id==Service::TMDB) R.setRawHeader("Authorization","Bearer "+Key(Id));
            if (Id==Service::TVDB && !Q.bearer_.isEmpty()) R.setRawHeader("Authorization","Bearer "+Q.bearer_);
            if (Id==Service::Plex) {
                R.setRawHeader("X-Plex-Product","HyperCommander");
                R.setRawHeader("X-Plex-Version",ProductVersion());
                R.setRawHeader("X-Plex-Platform","Windows");
                R.setRawHeader("X-Plex-Device","PC");
                R.setRawHeader("X-Plex-Device-Name","HyperCommander");
                R.setRawHeader("X-Plex-Client-Identifier",ClientId().toLatin1());
                R.setRawHeader("X-Plex-Language",Q.lang_.left(2).toLatin1());
                R.setRawHeader("X-Plex-Country",Q.lang_.right(2).toLatin1());
                if (!Q.login_) R.setRawHeader("X-Plex-Token",Key(Id));
                else if (Q.path_=="/api/v2/user") R.setRawHeader("X-Plex-Token",Q.bearer_);
            }
        }
        const bool Post=!Q.post_.isEmpty() || (Id==Service::Plex && Q.login_ && Q.path_=="/api/v2/pins");
        if (Post) R.setRawHeader("Content-Type",Id==Service::TVDB ? "application/json" : "application/x-www-form-urlencoded");
        auto* Net=Post ? manager_.post(R,Q.post_) : manager_.get(R);
        Item->reply_=Net;
        const auto Data=std::make_shared<QByteArray>();
        const int Limit=Q.image_ ? 8*1024*1024 : 2*1024*1024;
        Net->setReadBufferSize(65536);
        connect(Net,&QIODevice::readyRead,this,[Net,Data,Limit]{
            Data->append(Net->readAll());
            if (Data->size()>Limit) Net->abort();
        });
        connect(Net,&QNetworkReply::finished,this,[this,Item,Net,Data,Id,Limit]{
            Net->deleteLater();
            Item->reply_.clear();
            if (!active_.contains(Item->ticket_)) return;
            const auto& Q=Item->query_;
            const auto Code=Net->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto Location=Net->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
            if (Code>=300 && Code<400 && !Location.isEmpty() && !Q.login_ && Q.post_.isEmpty() && ++Item->redirects_<=4) {
                const auto Dest=Item->url_.resolved(Location);
                if (local_ ? (Dest.scheme()=="http" && Dest.host()=="127.0.0.1" && Dest.port()==local_ && Dest.userInfo().isEmpty()) :
                    (Q.image_ ? AllowedImageHost(Id,Dest) : AllowedHost(Id,Dest))) {
                    Item->url_=Dest;
                    return pump(Id);
                }
            }
            if (Id==Service::LRCLIB && Code==404) return finish(Item,{{},"tag-online-missing"});
            if (Id==Service::YES24 && Code==404 && !Q.image_ &&
                QJsonDocument::fromJson(*Data).object()["errorCode"].toString()=="SEARCH_001") return finish(Item,{{},"tag-online-missing"});
            if (Id==Service::KMAS && Code==200 && !Q.image_) if (const auto Failure=kmasFailure(QJsonDocument::fromJson(*Data))) {
                const bool Refused=Failure->contains(QStringLiteral("키"));
                if (Refused) revoked_.insert(Id);
                finish(Item,{{},Refused ? "tag-online-reconnect" : Failure->contains(QStringLiteral("초과")) ? "tag-online-limit" : "tag-online-response"});
                if (Refused) emit accountChanged();
                return;
            }
            const int AcoustError=Id==Service::AcoustID ?
                QJsonDocument::fromJson(*Data).object()["error"].toObject()["code"].toInt() : 0;
            if (AcoustError==4 || (Id==Service::TVDB && Q.login_ && Code==401)) {
                rejected_.insert(Id);
                finish(Item,{{},"tag-online-app-key"});
                emit accountChanged();
                return;
            }
            if (Code==401 || Code==403 || AcoustError==6 || AcoustError==21) {
                if (Rules(Id).credential_ && !(Id==Service::Plex && (Q.login_ || Q.image_))) revoked_.insert(Id);
                finish(Item,{{},"tag-online-reconnect"});
                if (Id!=Service::Plex) emit accountChanged();
                return;
            }
            if (Code==429 || Code==503) {
                const auto Header=Net->rawHeader("Retry-After");
                bool Numeric=false;
                const auto Seconds=Header.toLongLong(&Numeric);
                const auto Date=QDateTime::fromString(QString::fromLatin1(Header),Qt::RFC2822Date);
                const auto Wait=Numeric ? qBound(0LL,Seconds,86400LL)*1000 :
                    qBound(0LL,QDateTime::currentDateTimeUtc().msecsTo(Date),86400000LL);
                const auto Jitter=Id==Service::LRCLIB ? QRandomGenerator::global()->bounded(25,151) : 0;
                next_[Id]=qMax(next_[Id],timer_.elapsed()+qMax(Wait,1000LL<<Item->attempts_)+Jitter);
                if (Id!=Service::Plex && Item->attempts_++<2) return pump(Id);
                if (Id==Service::Plex && !Q.login_ && !Q.image_) revoked_.insert(Id);
                return finish(Item,{{},"tag-online-limit"});
            }
            if (Net->error()!=QNetworkReply::NoError || (Code!=200 && Code!=201) || Data->size()>Limit || !valid(*Data,Q)) {
                if (Id==Service::Plex && !Q.login_ && !Q.image_) revoked_.insert(Id);
                if (Id==Service::Plex && Q.login_ && Code!=200 && Code!=201)
                    return finish(Item,{{},"tag-online-unreachable"});
                return finish(Item,{{},"tag-online-response"});
            }
            if (!eligible(Q)) return finish(Item,{*Data});
            auto* Save=new QFutureWatcher<void>(this);
            Item->busy_=true;
            connect(Save,&QFutureWatcherBase::finished,this,[this,Save,Item,Data]{
                Save->deleteLater();
                finish(Item,{*Data});
            });
            Save->setFuture(QtConcurrent::run([Path=config_,At=now(),Id,Lang=Q.lang_,Account=Item->account_,
                Digest=Item->digest_,Days=qMin(Q.days_,Id==Service::TMDB ? 180 : 365),Data]{
                meta::SqliteMetaStore(Path+"/meta/meta.db",{}).PutLookup(Rules(Id).name_,Account,Lang,Digest,At,At+86400LL*Days,*Data);
            }));
        });
        emit requestDelay(Item->owner_,0);
    }
}
