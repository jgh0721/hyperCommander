#pragma once

/// UIs
#include "bookFolders.hpp"
#include "bookService.hpp"

/// 고유 라이브러리
#include "UniqueLibs/books/ui/bookPages.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QDesktopServices>
#include <QFutureWatcher>
#include <QPointer>
#include <QUrl>
#include <QSet>
#include <QTableWidget>
#include <QtConcurrent/QtConcurrentRun>
#include <utility>

namespace hc::books
{
    // 검색 색인은 처음부터 만든다. 저장소와의 연결은 사용자가 서적 쪽을 방문할 때까지 미룬다.
    class BookOptions final : public QObject
    {
        Q_DECLARE_TR_FUNCTIONS(BookOptions)
    public:
        explicit BookOptions(QWidget* Parent) : QObject(Parent), page_(ui::CreateSettingsPage(Parent))
        {
            page_->setObjectName("hc.settings.books");
            if (auto* Table = page_->findChild<QTableWidget*>())
                Table->setProperty("hc.settings.aliases", QStringList{tr("서적"), tr("책장"), tr("책 폴더"), tr("만화"),
                    tr("웹툰"), tr("전자책"), tr("표지 그림"), tr("읽기 기록"), "books", "EPUB", "PDF", "CBZ"});
        }

        ui::SettingsPage* Page() const { return page_; }

        void Open(BookService& Service)
        {
            if (service_) return;
            service_ = &Service;
            auto* Store = service_->Store();
            connect(page_, &ui::SettingsPage::requestSubmitted, this, &BookOptions::submit);
            connect(page_, &ui::SettingsPage::openFolderRequested, this, &BookOptions::openFolder);
            connect(service_, &BookService::catalogChanged, this, [this] { page_->SetFolderCounts(service_->FolderCounts()); });
            connect(service_, &BookService::failed, this, [this](const QString& Error) { status(Error); });
            connect(Store, &Library::cacheMeasured, this, [this](RequestId Id, qint64 Bytes) {
                if (Id == usage_) page_->SetCoverBytes(bytes_ = Bytes);
            });
            connect(Store, &Library::scanChanged, this, [this](RequestId Id, const ScanStatus& Value) {
                if (Id && (Id == preview_ || (Id == scan_ && !page_->window()->findChild<ui::FolderDialog*>()))) page_->SetScanStatus(Value);
            });
            connect(Store, &Library::finished, this, &BookOptions::finished);
            Load();
            usage_ = Store->Submit(CacheUsage{});
        }

        void Load()
        {
            if (!service_) return;
            initial_ = service_->Current();
            page_->SetSettings(initial_, service_->Locations(), bytes_);
            page_->SetFolderCounts(service_->FolderCounts());
        }

        bool Stage(const QStringList& NewFolders, QString& Error)
        {
            if (!staged_ && !service_ && NewFolders.isEmpty()) return true;
            const auto Latest = BookService::Read();
            auto Value = Latest;
            if (service_) {
                const auto Edited = page_->Capture();
                QSet<QString> Seen;
                for (const auto& F : Edited.folders_) {
                    const auto Key = FolderKey(F.path_);
                    if (Seen.contains(Key)) {
                        Error = tr("같은 책 폴더가 두 번 들어 있습니다. %1").arg(QDir::toNativeSeparators(F.path_));
                        return false;
                    }
                    Seen.insert(Key);
                }
                Value = MergeSettings(initial_, Edited, Latest);
            }
            AppendFolders(Value, NewFolders);
            if (!staged_ && BookService::Encode(Value) == BookService::Encode(Latest)) return true;
            staged_ = true;
            return BookService::Stage(Value, Error);
        }

        void Applied()
        {
            staged_ = false;
            BookService::Applied();
            Load();
        }

    private:
        void status(const QString& Text)
        {
            ScanStatus Value;
            Value.error_ = Text;
            Value.running_ = scan_ != 0;
            // 폴더 창이 열려 있으면 SetScanStatus가 미리 보기에만 전달된다.
            // 그동안 끝난 요청은 창이 닫힌 뒤 본문에 보여 주고 다시 읽기 단추를 갱신한다.
            lastStatus_ = Value;
            if (auto* Dialog = page_->window()->findChild<ui::FolderDialog*>()) {
                if (waiting_ == Dialog) return;
                waiting_ = Dialog;
                connect(Dialog, &QObject::destroyed, this, [this] {
                    if (!waiting_) page_->SetScanStatus(lastStatus_);
                }, Qt::QueuedConnection);
                return;
            }
            page_->SetScanStatus(Value);
        }

        void openFolder(const QString& Path)
        {
            auto* Watch = new QFutureWatcher<bool>(this);
            connect(Watch, &QFutureWatcher<bool>::finished, this, [this, Watch] {
                status(Watch->result() ? tr("폴더를 열었습니다.") : tr("폴더를 열지 못했습니다."));
                Watch->deleteLater();
            });
            Watch->setFuture(QtConcurrent::run([Path] { return QDesktopServices::openUrl(QUrl::fromLocalFile(Path)); }));
        }

        void submit(Request Value)
        {
            auto* Store = service_->Store();
            if (const auto* ScanRequest = std::get_if<Scan>(&Value)) {
                if (ScanRequest->preview_) {
                    if (preview_) Store->Cancel(preview_);
                    previewPath_ = ScanRequest->folder_.path_;
                    preview_ = Store->Submit(std::move(Value));
                    if (auto* Dialog = page_->window()->findChild<ui::FolderDialog*>()) {
                        const auto Id = preview_;
                        connect(Dialog, &QDialog::finished, this, [this, Id] {
                            if (Id == preview_) service_->Store()->Cancel(std::exchange(preview_, 0));
                        });
                    }
                    return;
                }
                if (scan_) return;
                scan_ = Store->Submit(std::move(Value));
                pending_[scan_] = tr("다시 읽었습니다.");
            } else if (const auto* Edit = std::get_if<Change>(&Value)) {
                const auto Message = std::holds_alternative<ClearCovers>(*Edit) ? tr("표지 그림을 비웠습니다.") :
                    std::holds_alternative<ImportHistory>(*Edit) ? tr("읽기 기록을 옮겼습니다.") :
                    std::holds_alternative<ImportLibrary>(*Edit) ? tr("책장을 가져왔습니다.") : tr("책장을 내보냈습니다.");
                pending_[Store->Submit(std::move(Value))] = Message;
            } else return;
            status(tr("처리 중…"));
        }

        void finished(RequestId Id, const QString& Error)
        {
            if (!Id) return;
            if (Id == preview_ || Id == usage_) {
                if (Id == preview_) {
                    preview_ = 0;
                    if (!Error.isEmpty() && Error != "cancelled") page_->SetScanStatus({previewPath_, Error});
                } else {
                    usage_ = 0;
                    if (!Error.isEmpty() && Error != "cancelled") status(Error);
                }
                return;
            }
            if (!pending_.contains(Id)) return;
            const auto Message = pending_.take(Id);
            if (Id == scan_) scan_ = 0;
            status(Error.isEmpty() ? Message : Error == "cancelled" ? tr("취소했습니다.") : tr("실패했습니다. %1").arg(Error));
            if (Error.isEmpty()) usage_ = service_->Store()->Submit(CacheUsage{});
        }

        ui::SettingsPage* page_;
        BookService* service_ = nullptr;
        Settings initial_;
        QPointer<ui::FolderDialog> waiting_;
        ScanStatus lastStatus_;
        QString previewPath_;
        QHash<RequestId, QString> pending_;
        RequestId usage_ = 0, preview_ = 0, scan_ = 0;
        qint64 bytes_ = 0;
        bool staged_ = false;
    };
}
