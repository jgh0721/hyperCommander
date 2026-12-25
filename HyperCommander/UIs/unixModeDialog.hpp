#pragma once
#include "dialogShell.hpp"
#include "commonLibs/storage/storage.hpp"
#include <QFutureWatcher>
#include <memory>

class QGridLayout;
namespace hc::qt { class ElidedLabel; }

namespace hc::ui
{
    // 서버 파일의 유닉스 권한(읽기 · 쓰기 · 실행)을 보고 바꾼다. SFTP와 파일 시스템 플러그인이 함께 쓴다.
    class UnixModeDialog final : public DialogShell
    {
        Q_OBJECT
    public:
        struct Target
        {
            QString name_;
            storage::EntrySnapshot entry_;
            // 서버가 알려 주지 않았으면 비어 있다.
            std::optional<quint32> mode_;
        };
        // 작업 스레드에서 항목마다 부른다. 돌려준 글자가 비어 있으면 성공이다.
        using Setter = std::function<QString(const storage::EntrySnapshot&, quint32, std::stop_token)>;
        // Apply가 없으면 ReadOnly에 적은 이유와 함께 보기만 한다.
        UnixModeDialog(QList<Target> Targets, const QString& Where, Setter Apply, const QString& ReadOnly, QWidget* Parent = nullptr);
        ~UnixModeDialog() override;
        bool Changed() const { return changed_; }
        // 'drwxr-xr-x'에서 앞의 종류 글자를 뺀 아홉 글자.
        static QString Letters(quint32 Mode);
    protected:
        void accept() override;
        void reject() override;
    private:
        struct Progress { std::stop_source stop_; std::atomic_int done_ = 0; };
        struct Outcome { int changed_ = 0; QStringList errors_; bool stopped_ = false; };
        // 각 비트를 켤지 끌지. 어느 쪽도 아니면 항목마다 있던 값을 둔다.
        std::pair<quint32, quint32> masks() const;
        void fromChecks();
        void fromOctal();
        void sync();
        void finish(const Outcome& Result);
        QList<Target> targets_;
        Setter apply_;
        QCheckBox* bits_[12]{};
        QLineEdit* octal_ = nullptr;
        QLabel* current_ = nullptr;
        QTimer* timer_ = nullptr;
        std::shared_ptr<Progress> progress_;
        bool busy_ = false, changed_ = false, syncing_ = false;
    };
}
