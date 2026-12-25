#pragma once
#include "commonLibs/columns/columnQueryEngine.hpp"
#include "commonLibs/storage/storage.hpp"
#include "pluginHost/pluginProcess.hpp"
#include <QFutureWatcher>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QtConcurrentRun>

// 파일 시스템 플러그인(WFX) 한 연결의 이름 · 제공 함수 · 열. 위치(wfx:<연결>:\…)로 찾는다.
// 프로세스는 탭의 제공자가 소유하고 여기서는 약하게만 잡는다. 탭을 닫으면 프로세스도 끝난다.
namespace hc::wfx
{
    struct Details
    {
        // 아직 읽는 중이면 false. 기본 보기를 두 번 바꾸지 않도록 기다린다.
        bool ready_ = false;
        // 로컬 파일을 모아 보이는 플러그인. 보기 · 편집 · 실행은 원래 파일로 한다.
        bool local_ = false;
        QVector<columns::FieldDefinition> fields_;
        QHash<QString, std::pair<int, int>> queries_;
        std::optional<columns::ColumnProfile> view_;
    };
    struct Event { int type_ = 0; qint64 utcMs_ = 0; };
    struct Opened { int code_ = 0; QString target_; };

    class Mount final
    {
    public:
        Mount(QString Key, QString Name, QString Binary, QString Manifest, QSet<QString> Exports,
            std::weak_ptr<plugins::PluginProcess> Process);
        const QString& Key() const { return key_; }
        const QString& Name() const { return name_; }
        const QString& Binary() const { return binary_; }
        const QString& Manifest() const { return manifest_; }
        // ANSI 함수만 있는 플러그인도 같은 기능을 낸다.
        bool Has(const QString& Export) const { return exports_.contains(Export) || exports_.contains(Export + 'W'); }
        std::shared_ptr<const Details> Info() const;

        // 아래는 모두 플러그인을 기다린다. 작업 스레드에서만 부른다.
        storage::Result<QJsonObject> Query(QJsonObject Request, storage::OperationContext Context = {},
            plugins::Turn Order = plugins::Turn::Auxiliary) const;
        storage::Result<Opened> Execute(const QString& Path, const QString& Verb, storage::OperationContext Context = {}) const;
        storage::Result<QVector<Event>> Events(storage::OperationContext Context = {}) const;
        storage::Result<QString> LocalPath(const QString& Path, storage::OperationContext Context = {}) const;
        columns::CellValue Value(const QString& Path, const QString& Field, std::stop_token Stop, bool Explicit) const;
        void SetBackgroundConsent(bool Allowed) const;
        bool AsksBackground() const { return asksBackground_; }
        // 명령을 받지 않는다고 답한 플러그인에는 다시 보내지 않는다.
        bool TakesCommands() const { return Has("FsExecuteFile") && !refusesCommands_; }
        void RefuseCommands() const { refusesCommands_ = true; }
        bool Alive() const { return !process_.expired(); }
        void Load();
    private:
        const QString key_, name_, binary_, manifest_;
        const QSet<QString> exports_;
        const std::weak_ptr<plugins::PluginProcess> process_;
        bool asksBackground_ = false;
        mutable std::atomic_bool refusesCommands_ = false;
        mutable std::mutex lock_;
        std::shared_ptr<const Details> info_ = std::make_shared<Details>();
    };

    class Mounts final : public QObject
    {
        Q_OBJECT
    public:
        static Mounts& Shared();
        // 연결을 만든 작업 스레드에서 부른다. 이름은 바로 읽고 나머지는 뒤에서 읽어 Changed로 알린다.
        void Register(const std::string& Key, const std::shared_ptr<plugins::PluginProcess>& Process,
            const QString& Binary, const QString& Manifest);
        std::shared_ptr<Mount> Find(const QString& Locator) const;
        std::shared_ptr<Mount> Find(const storage::Locator& At) const;
        // 같은 플러그인 파일로 연 연결들. 빈 글자면 열린 연결 전부.
        QList<std::shared_ptr<Mount>> OfBinary(const QString& Binary = {}) const;
    signals:
        void Changed(const QString& Key);
        // 플러그인을 거쳐 폴더 내용이 달라졌을 수 있다(명령 전달 뒤).
        void Modified(const QString& Key);
    private:
        mutable std::mutex lock_;
        QHash<QString, std::shared_ptr<Mount>> mounts_;
    };

    bool IsWfx(const storage::Locator& At);
    // wfx:<연결>:\배포 서버\htdocs → \배포 서버\htdocs
    QString RemotePath(const QString& Locator);
    QString Locator(const Mount& At, const QString& Path);
    // 화면에 보이는 위치: FTPS:\배포 서버\htdocs. 연결을 모르면 빈 글자.
    QString DisplayPath(const QString& Locator);
    // 플러그인 위치면 보이는 위치로, 아니면 받은 글자 그대로.
    QString Shown(const QString& Path);
    // 화면에 보인 위치를 이 연결의 위치로 되돌린다. 다른 이름이면 빈 글자.
    QString ParseDisplay(const Mount& At, const QString& Text);
    // 플러그인이 가리킨 위치(이 플러그인 안 · 이 PC · 네트워크)를 검사해 이동할 수 있는 글자로 바꾼다. 잘못된 위치면 빈 글자.
    QString Target(const Mount& At, const QString& Text);
    // 화면에 보일 이유. 코드는 뒤에 작게 붙인다.
    QString Explain(const storage::Error& Failure);
    // 로컬 파일을 모아 보이는 플러그인이면 내용을 원래 파일에서 읽는 제공자, 아니면 받은 그대로.
    std::shared_ptr<storage::IStorageProvider> LinkedReader(std::shared_ptr<storage::IStorageProvider> Reader, const storage::Locator& At);
    // 도구 설명이 플러그인 글자를 HTML로 해석하지 않게 한다.
    QString ToolTip(const QString& Text);
    // 플러그인 최상위 바로 아래 폴더가 연결 하나다.
    QString Connection(const QString& Path);
    // 플러그인이 준 글자에서 줄바꿈 · 방향 바꿈 문자를 빼고 길이를 줄인다.
    QString PlainText(QString Text, int Limit = 256);
    // 단추 · 메뉴 글자. '&'가 단축키가 되지 않게 한다.
    QString PlainLabel(const QString& Text, int Limit = 256);
    std::optional<columns::ColumnProfile> ViewProfile(const QJsonObject& View, const QString& Name, const QString& Binary,
        const QVector<columns::FieldDefinition>& Fields);
    // 플러그인 열은 여기서 읽고 나머지는 Next에 맡긴다.
    columns::QueryEngine::Loader WithFields(columns::QueryEngine::Loader Next, bool Explicit = false);

    // 플러그인이 멈춰도 다른 작업이 쓰는 스레드를 막지 않도록 따로 둔다.
    QThreadPool* Pool();
    template<class Work, class Done> void Later(QObject* Owner, Work Run, Done Finish)
    {
        using Value = std::invoke_result_t<Work>;
        auto* Watcher = new QFutureWatcher<Value>(Owner);
        QObject::connect(Watcher, &QFutureWatcherBase::finished, Owner, [Watcher, Finish]() mutable {
            Watcher->deleteLater();
            Finish(Watcher->result());
        });
        Watcher->setFuture(QtConcurrent::run(Pool(), std::move(Run)));
    }
}
