#include "stdafx.h"
#include "compareExchange.hpp"
#include "runtime/compareStorage.hpp"
#include "compareWindow.hpp"
#include "directoryView.hpp"
#include "runtime/directoryPlan.hpp"
#include <ScintillaEditBase.h>
#include <Scintilla.h>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QTimeZone>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include "UniqueLibs/qtDialogOutline.hpp"
#include <QProgressDialog>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace hc::compare
{
    namespace
    {
        using Sheet = QList<QStringList>;
        Sheet parseSheet(const QByteArray& Data, QChar Delimiter, int& Multiline)
        {
            if (Data.size() > 16 * 1024 * 1024) throw Failure("TableSizeLimit");
            const QString Text = QString::fromUtf8(Data);
            Sheet Rows;
            QStringList Row;
            QString Field;
            bool Quoted = false, Closed = false, Newline = false;
            int Cells = 0;
            for (qsizetype I = 0; I <= Text.size(); ++I) {
                const bool End = I == Text.size();
                const QChar C = End ? QChar('\n') : Text[I];
                if (Quoted) {
                    if (End) throw Failure("TableUnclosedQuote");
                    if (C == '"') {
                        if (I + 1 < Text.size() && Text[I + 1] == '"') { ++I; Field += C; }
                        else { Quoted = false; Closed = true; }
                    } else { Field += C; Newline |= C == '\r' || C == '\n'; }
                } else if (C == Delimiter || C == '\n' || C == '\r') {
                    if (End && Field.isEmpty() && Row.isEmpty() && !Closed) break;
                    if (++Cells > 100000 || Row.size() >= 512) throw Failure("TableCellLimit");
                    Row << Field; Field.clear(); Closed = false;
                    if (C != Delimiter) {
                        Rows << Row; Row.clear(); Multiline += Newline; Newline = false;
                        if (C == '\r' && I + 1 < Text.size() && Text[I + 1] == '\n') ++I;
                    }
                } else if (Closed) throw Failure("TableAfterQuote");
                else if (C == '"' && Field.isEmpty()) Quoted = true;
                else Field += C;
            }
            return Rows;
        }
        QStringList strings(const QJsonValue& Value)
        {
            QStringList List;
            for (const auto& Item : Value.toArray()) List << Item.toString();
            return List;
        }
        void showTable(QWidget* Parent, const std::array<QByteArray, 2>& Text, bool Tabs)
        {
            QDialog Dialog(Parent); Dialog.setWindowTitle(QObject::tr("표 비교 · 읽기 전용")); Dialog.resize(940, 600);
            auto* Layout = new QVBoxLayout(&Dialog); auto* Bar = new QHBoxLayout; Layout->addLayout(Bar);
            auto* Delimiter = new QComboBox(&Dialog); Delimiter->addItems({"CSV  ,", "TSV  ⇥", ";", "|"}); Delimiter->setCurrentIndex(Tabs);
            auto* Header = new QCheckBox(QObject::tr("첫 행은 열 이름"), &Dialog); Header->setChecked(true);
            auto* Key = new QComboBox(&Dialog); Key->setObjectName("tableKey");
            auto* Status = new QLabel(&Dialog); Status->setTextFormat(Qt::PlainText);
            Bar->addWidget(Delimiter); Bar->addWidget(Header); Bar->addWidget(new QLabel(QObject::tr("키 열"))); Bar->addWidget(Key); Bar->addWidget(Status, 1);
            auto* Table = new QTableWidget(&Dialog); Layout->addWidget(Table);
            Table->setEditTriggers(QAbstractItemView::NoEditTriggers); Table->setSortingEnabled(true);
            auto Refresh = [&] {
                Table->setSortingEnabled(false); Table->clear(); Table->setRowCount(0);
                try {
                    const auto Diff = CompareSheet(Text, QString(",\t;|")[Delimiter->currentIndex()], Header->isChecked(), std::max(0, Key->currentIndex()));
                    const QSignalBlocker Guard(Key);
                    const auto At = Key->currentIndex(); Key->clear(); Key->addItems(Diff.names_); Key->setCurrentIndex(std::max(0, At));
                    Table->setColumnCount(int(Diff.names_.size()) + 1);
                    Table->setHorizontalHeaderLabels(QStringList{QObject::tr("행 상태")} + Diff.names_);
                    for (const auto& Row : Diff.rows_) {
                        const int Index = Table->rowCount(); Table->insertRow(Index);
                        for (int C = 0; C < Row.size(); ++C) {
                            auto* Cell = new QTableWidgetItem(Row[C]);
                            if (Diff.changed_.contains({Index, C})) Cell->setBackground(QColor(218, 130, 28, 98));
                            Table->setItem(Index, C, Cell);
                        }
                    }
                    Status->setText(QObject::tr("변경 %1셀 · 순서 %2행 · 중복/빈 키 %3행 · 여러 줄 %4행")
                        .arg(Diff.changed_.size()).arg(Diff.moved_).arg(Diff.invalid_).arg(Diff.multiline_));
                    Table->setSortingEnabled(true); Table->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
                } catch (const std::exception& Error) { Status->setText(QObject::tr("표 형식 확인 · ") + QString::fromUtf8(Error.what())); }
            };
            QObject::connect(Key, &QComboBox::currentIndexChanged, &Dialog, Refresh);
            auto Reset = [&] { const QSignalBlocker Guard(Key); Key->clear(); Refresh(); };
            QObject::connect(Header, &QCheckBox::toggled, &Dialog, Reset); QObject::connect(Delimiter, &QComboBox::currentIndexChanged, &Dialog, Reset);
            Refresh(); Dialog.exec();
        }
    }
    SheetComparison CompareSheet(const std::array<QByteArray, 2>& Text, QChar Delimiter, bool Header, int Key)
    {
        SheetComparison Result;
        std::array<Sheet, 2> Sheets;
        std::array<QHash<QString, QList<int>>, 2> Index;
        for (int Side = 0; Side < 2; ++Side) {
            auto& Rows = Sheets[Side]; Rows = parseSheet(Text[Side], Delimiter, Result.multiline_);
            if (Rows.isEmpty()) throw Failure("TableEmpty");
            const int Width = int(Rows.first().size());
            QStringList Names;
            if (Header) Names = Rows.takeFirst();
            else for (int I = 0; I < Width; ++I) Names << QString::number(I + 1);
            if (Side == 0) Result.names_ = Names;
            if (Names != Result.names_ || Key < 0 || Key >= Width) throw Failure("TableColumnsMismatch");
            for (int I = 0; I < Rows.size(); ++I) {
                if (Rows[I].size() != Width) throw Failure("TableRowWidthMismatch");
                Index[Side][Rows[I][Key]].append(I);
            }
        }
        for (int Side = 0; Side < 2; ++Side) {
            for (int I = 0; I < Sheets[Side].size(); ++I) {
                const auto& Row = Sheets[Side].at(I);
                const auto& Id = Row[Key];
                const auto A = Index[0].value(Id), B = Index[1].value(Id);
                const auto Prefix = Side ? "R " : "L ";
                if (Id.trimmed().isEmpty() || A.size() > 1 || B.size() > 1) {
                    ++Result.invalid_;
                    Result.rows_ << (QStringList{Prefix + (Id.trimmed().isEmpty() ? QObject::tr("빈 키") : QObject::tr("중복 키"))} + Row);
                } else if (A.isEmpty() || B.isEmpty()) Result.rows_ << (QStringList{Prefix + QObject::tr("전용")} + Row);
                else if (!Side) {
                    QStringList Values{QString("%1 → %2").arg(I + 1).arg(B[0] + 1)};
                    Result.moved_ += I != B[0];
                    const auto& Other = Sheets[1].at(B[0]);
                    for (int C = 0; C < Row.size(); ++C) {
                        if (Row[C] == Other[C]) Values << Row[C];
                        else {
                            Result.changed_.insert({int(Result.rows_.size()), C + 1});
                            Values << Row[C] + " → " + Other[C];
                        }
                    }
                    Result.rows_ << Values;
                }
            }
        }
        return Result;
    }
    QByteArray UnifiedPatch(const std::array<QByteArray, 2>& Text, const std::vector<PairChange>& Changes)
    {
        if (Changes.empty()) return {};
        const auto LinesOf = [&](int Side) { return SplitLines({Text[Side].constData(), std::size_t(Text[Side].size())}); };
        const auto Left = LinesOf(0), Right = LinesOf(1);
        QByteArray Out("--- a/input\n+++ b/input\n");
        auto Append = [&](char Prefix, std::string_view Line) {
            Out += Prefix; Out.append(Line.data(), Line.size());
            if (!Line.ends_with('\n')) Out += "\n\\ No newline at end of file\n";
        };
        auto Range = [](int Begin, int End) {
            return QByteArray::number(Begin + (End != Begin)) + ',' + QByteArray::number(End - Begin);
        };
        for (std::size_t I = 0; I < Changes.size();) {
            auto Last = I;
            while (Last + 1 < Changes.size() && Changes[Last + 1].begin_ <= Changes[Last].end_ + 6) ++Last;
            const auto& Final = Changes[Last];
            const int Before = std::min(3, int(Changes[I].begin_));
            const int After = std::min(3, int(Left.size()) - int(Final.end_));
            int At = int(Changes[I].begin_) - Before;
            Out += "@@ -" + Range(At, int(Final.end_) + After) + " +" +
                Range(int(Changes[I].otherBegin_) - Before, int(Final.otherEnd_) + After) + " @@\n";
            for (; I <= Last; ++I) {
                const auto& Hunk = Changes[I];
                while (At < int(Hunk.begin_)) Append(' ', Left.at(At++));
                while (At < int(Hunk.end_)) Append('-', Left.at(At++));
                for (auto J = Hunk.otherBegin_; J < Hunk.otherEnd_; ++J) Append('+', Right.at(J));
            }
            for (int J = 0; J < After; ++J) Append(' ', Left.at(At++));
        }
        return Out;
    }

    QByteArray OfflineReport(const Result& Comparison, int Pair)
    {
        QString Html = QStringLiteral("<!doctype html><html lang=ko><meta charset=utf-8><title>HyperCompare</title>"
            "<style>body{font:16px system-ui;margin:4% 8%;color:#172942}summary{cursor:pointer;padding:.6em}"
            "details{border-bottom:1px solid #ccd6de}p{padding-left:2em}</style><h1>HyperCompare</h1>");
        Html += "<p>" + Comparison.outcome_.toHtmlEscaped() + " · " + Comparison.directoryLevel_.toHtmlEscaped() + "</p>";
        if (Comparison.directories_) {
            for (const auto& Row : Comparison.entries_) {
                Html += "<details><summary>" + Row.path_.toHtmlEscaped() + " · " +
                    (Comparison.directoryLevel_ == "metadata" && Row.Status() == "Equal" ? QObject::tr("크기·시각 일치 / 내용 미확인") : Row.Status().toHtmlEscaped()) + "</summary>";
                int Side = 0;
                for (const auto& Item : Row.sides_) {
                    ++Side;
                    if (Item.present_) Html += QString("<p>FILE %1 · %2 B · %3</p>").arg(Side).arg(Item.size_)
                        .arg(QDateTime::fromMSecsSinceEpoch(Item.modified_, QTimeZone::UTC).toString(Qt::ISODate));
                }
                Html += "</details>";
            }
        } else if (const auto& Selected = Comparison.pairViews_.at(Pair)) {
            if (Comparison.textComparison_["encodingOnly"].toBool()) Html += QObject::tr("<p>내용 동일 · 바이트 다름</p>");
            for (const auto& Change : Selected->changes_)
                Html += QString("<p>− %1 (%2) &nbsp; + %3 (%4)</p>").arg(Change.begin_ + 1).arg(Change.end_ - Change.begin_)
                    .arg(Change.otherBegin_ + 1).arg(Change.otherEnd_ - Change.otherBegin_);
        }
        return (Html + "</html>").toUtf8();
    }

    namespace
    {
        constexpr qint64 MaxFile = 64 * 1024 * 1024;
        QByteArray readReviewFile(const QString& FileName)
        {
            QFile File(FileName);
            if (!File.open(QIODevice::ReadOnly) || File.size() > MaxFile) throw Failure("ReviewReadLimit");
            const auto Data = File.read(MaxFile + 1);
            if (Data.size() > MaxFile || File.error() != QFile::NoError) throw Failure("ReviewReadFailure");
            return Data;
        }
        void saveReview(QWidget* Parent, const QString& Filter, const QByteArray& Data)
        {
            if (Data.size() > MaxFile) throw Failure("ReviewSizeLimit");
            const auto Path = QFileDialog::getSaveFileName(Parent, QObject::tr("새 파일로 내보내기"), {}, Filter);
            if (Path.isEmpty()) return;
            QFile File(Path);
            if (!File.open(QIODevice::WriteOnly | QIODevice::NewOnly)) throw Failure("ReviewRequiresNewFile");
            if (File.write(Data) != Data.size() || !File.flush()) { File.remove(); throw Failure("ReviewWriteFailure"); }
        }
        void readOnlyView(QWidget* Parent, const QString& Title, const QString& Text)
        {
            QDialog Dialog(Parent); Dialog.setWindowTitle(Title); Dialog.resize(950, 640);
            auto* Layout = new QVBoxLayout(&Dialog);
            auto* Viewer = new QPlainTextEdit(&Dialog); Viewer->setReadOnly(true); Viewer->setPlainText(Text);
            Viewer->setLineWrapMode(QPlainTextEdit::NoWrap); Layout->addWidget(Viewer); Dialog.exec();
        }
        QJsonObject snapshot(QWidget* Parent, const DirectorySnapshot& Root, const DirectoryPolicy& Policy)
        {
            QProgressDialog Dialog(QObject::tr("폴더 SHA-256 확인 중…"), QObject::tr("취소"), 0, 0, Parent);
            hc::ui::InstallDialogOutline(&Dialog);
            Dialog.setWindowModality(Qt::WindowModal);
            QFutureWatcher<QJsonObject> Watcher;
            std::atomic_bool Canceled = false;
            QObject::connect(&Watcher, &QFutureWatcher<QJsonObject>::finished, &Dialog, &QDialog::accept);
            QObject::connect(&Dialog, &QProgressDialog::canceled, &Dialog, [&] { Canceled = true; });
            Watcher.setFuture(QtConcurrent::run([Root, Policy, &Canceled] {
                Budget Limits; Limits.canceled_ = &Canceled; Limits.deadline_ = std::chrono::steady_clock::now() + std::chrono::minutes(10);
                try { return CaptureReviewSnapshot(Root, Policy, Limits); }
                catch (const std::exception& Error) { return QJsonObject{{"error", QString::fromUtf8(Error.what())}}; }
            }));
            Dialog.exec(); Watcher.waitForFinished();
            auto Value = Watcher.result();
            if (Value.contains("error")) throw Failure(Value["error"].toString().toStdString());
            return Value;
        }
        QJsonArray identities(const Result& Comparison)
        {
            QJsonArray Hashes;
            if (Comparison.directories_) {
                for (const auto& Root : *Comparison.directories_) {
                    QCryptographicHash Hash(QCryptographicHash::Sha256);
                    for (const auto& Entry : Root.entries_) {
                        Hash.addData(Entry.path_.toUtf8()); Hash.addData(QByteArray::number(Entry.modifiedUtcMs_));
                        Hash.addData(QByteArray::number(Entry.size_));
                    }
                    Hashes.append(QString::fromLatin1(Hash.result().toHex()));
                }
            } else for (const auto& File : Comparison.inputs_) Hashes.append(QString::fromLatin1(File.RawHash().toHex()));
            return Hashes;
        }
        bool localPath(QString Path)
        {
            if (RemotePath(Path)) { const auto At = remote::Parse(Path); return At && remote::Uri(*At) == Path; }
            Path = QDir::fromNativeSeparators(Path);
            return Path.size() > 2 && Path[0].isLetter() && Path.mid(1, 2) == ":/" && !Path.mid(2).contains(':') && !Path.contains(QChar::Null);
        }
    }
    QJsonObject CaptureReviewSnapshot(const DirectorySnapshot& Root, const DirectoryPolicy& Policy, const Budget& Limits)
    {
        QJsonObject Files;
        for (const auto& Entry : Root.entries_) {
            Limits.Check();
            const auto Evidence = DirectoryEntryEvidence(Root.Expand(Entry), Limits);
            Files.insert(Entry.path_, QJsonObject{{"size", Evidence["size"]}, {"sha256", Evidence["sha256"]},
                {"directory", Entry.directory_}, {"modified", QString::number(Entry.modifiedUtcMs_)}});
        }
        ValidateDirectory(Root, Policy, Limits);
        return {{"kind", "HyperCompareSnapshot1"}, {"created", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
            {"include", QJsonArray::fromStringList(Policy.include_)}, {"exclude", QJsonArray::fromStringList(Policy.exclude_)},
            {"excluded", Root.excluded_}, {"files", Files}};
    }
    QString CompareReviewSnapshots(const QJsonObject& A, const QJsonObject& B)
    {
        if (A["kind"] != "HyperCompareSnapshot1" || B["kind"] != A["kind"] || !A["files"].isObject() || !B["files"].isObject())
            throw Failure("InvalidSnapshot");
        QStringList Lines;
        for (const auto& Info : {A, B}) {
            Lines << QObject::tr("%1 · 포함 %2 · 제외 %3 (%4개)").arg(Info["created"].toString(),
                strings(Info["include"]).join(", "), strings(Info["exclude"]).join(", ")).arg(Info["excluded"].toInteger());
        }
        if (A["include"] != B["include"] || A["exclude"] != B["exclude"]) Lines << QObject::tr("주의 · 비교 대상 필터가 서로 다릅니다.");
        const auto Before = A["files"].toObject(), After = B["files"].toObject();
        auto Names = Before.keys() + After.keys(); Names.removeDuplicates(); Names.sort();
        for (const auto& Name : Names) {
            const auto L = Before[Name].toObject(), R = After[Name].toObject();
            const auto Status = !Before.contains(Name) ? QObject::tr("추가") : !After.contains(Name) ? QObject::tr("제거") :
                L["directory"] != R["directory"] ? QObject::tr("종류 변경") :
                L["directory"].toBool() && R["directory"].toBool() ? QObject::tr("폴더") :
                L["sha256"].toString().size() != 64 || R["sha256"].toString().size() != 64 ? QObject::tr("미확인") :
                L["sha256"] != R["sha256"] ? QObject::tr("내용 변경") :
                L["modified"] != R["modified"] ? QObject::tr("시각 변경") : QObject::tr("동일");
            Lines << Status + "\t" + Name;
        }
        return Lines.join('\n');
    }
    QJsonObject CompareWindow::ReviewSession() const
    {
        if (busy() || dirty_ || merge_ || request_.resourceLifetime_ || (!currentPair() && !result_.directories_)) throw Failure("ReviewSessionUnavailable");
        QJsonArray Paths, Encodings, Positions;
        for (const auto& Path : {request_.file1_, request_.file2_, request_.file3_, request_.base_}) {
            if (!Path.isEmpty() && !localPath(Path)) throw Failure("LocalSessionPathsRequired");
            Paths.append(Path);
        }
        for (int Side = 0; Side < 3; ++Side) Encodings.append(InputEncoding(request_, Side));
        for (auto* Editor : editors_) Positions.append(int(Editor->send(SCI_LINEFROMPOSITION, Editor->send(SCI_GETCURRENTPOS))));
        const auto& Policy = request_.directory_;
        QJsonObject Session{{"kind", "HyperCompareSession1"}, {"paths", Paths}, {"ids", identities(result_)},
            {"encoding", Encodings}, {"syntax", request_.syntax_}, {"equality", request_.textEquality_},
            {"level", Policy.level_}, {"include", QJsonArray::fromStringList(Policy.include_)}, {"exclude", QJsonArray::fromStringList(Policy.exclude_)},
            {"positions", Positions}, {"pair", pairIndex_}, {"review", reviewOptions_}};
        if (result_.directories_) Session["folder"] = directory_->Position();
        return Session;
    }
    CompareWindow* CompareWindow::OpenReviewSession(const QJsonObject& Session)
    {
        const auto Paths = strings(Session["paths"]);
        if (Session["kind"] != "HyperCompareSession1" || Paths.size() != 4 || Paths[0].isEmpty() || Paths[1].isEmpty())
            throw Failure("InvalidSession");
        for (const auto& Input : Paths) if (!Input.isEmpty() && !localPath(Input)) throw Failure("LocalSessionPathsRequired");
        Request Input;
        Input.file1_ = Paths[0]; Input.file2_ = Paths[1]; Input.file3_ = Paths[2]; Input.base_ = Paths[3];
        Input.syntax_ = Session["syntax"].toString("auto"); Input.textEquality_ = Session["equality"].toString("content");
        Input.directory_.level_ = Session["level"].toString("bytes");
        Input.directory_.include_ = strings(Session["include"]); Input.directory_.exclude_ = strings(Session["exclude"]);
        for (int Side = 0; Side < 3; ++Side) Input.inputEncodings_[Side] = Session["encoding"].toArray().at(Side).toString();
        Input.readOnlyInputs_ = true;
        auto* Window = new CompareWindow(Input); Window->resume_ = Session;
        Window->setAttribute(Qt::WA_DeleteOnClose); Window->show();
        return Window;
    }
    void CompareWindow::restoreReview()
    {
        if (resume_.isEmpty()) return;
        const auto Session = std::exchange(resume_, QJsonObject{});
        reviewOptions_ = Session["review"].toObject();
        if (result_.directories_) directory_->RestorePosition(Session["folder"].toObject());
        else {
            if (result_.operation_ == "compare3") pairSelector_->setCurrentIndex(qBound(0, Session["pair"].toInt(), 2));
            const auto Positions = Session["positions"].toArray();
            for (int Side = 0; Side < editors_.size(); ++Side) {
                auto* Editor = editors_[Side];
                Editor->send(SCI_GOTOLINE, qBound(0, Positions.at(Side).toInt(), int(Editor->send(SCI_GETLINECOUNT)) - 1));
            }
        }
        if (Session["ids"] != identities(result_)) state_->setText(tr("세션 저장 이후 원본 변경 · ") + state_->text());
    }
    void CompareWindow::setupExchange(QMenu* Menu)
    {
        Menu->addSeparator();
        auto Add = [this, Menu](const QString& Name, const QString& Title, auto Work) {
            auto* Action = Menu->addAction(Title, this, [this, Work] {
                if (busy()) return;
                try { Work(); }
                catch (const std::exception& Error) { state_->setText(tr("검토 작업 중단 · ") + QString::fromUtf8(Error.what())); }
            });
            Action->setObjectName(Name); return Action;
        };
        auto PairText = [this]() {
            const auto* Pair = currentPair();
            if (!Pair) throw Failure("TextPairRequired");
            return std::array{result_.inputs_[Pair->inputs_[0]].utf8_, result_.inputs_[Pair->inputs_[1]].utf8_};
        };
        auto* Table = Add("reviewTable", tr("CSV / TSV 키 비교…"), [this, PairText] {
            showTable(this, PairText(), request_.file1_.endsWith(".tsv", Qt::CaseInsensitive));
        });
        auto* Html = Add("reviewHtml", tr("오프라인 HTML · 본문과 전체 경로 제외…"), [this] {
            saveReview(this, "HTML (*.html)", OfflineReport(result_, pairIndex_));
        });
        auto* Patch = Add("reviewPatch", tr("통합 diff 내보내기 · 원문 포함…"), [this, PairText] {
            auto Text = PairText();
            saveReview(this, "Unified diff (*.patch)", UnifiedPatch(Text, currentPair()->changes_));
        });
        Add("readPatch", tr("패치 열기 · 읽기 전용…"), [this] {
            const auto File = QFileDialog::getOpenFileName(this, tr("패치 열기"), {}, "Unified diff (*.diff *.patch)");
            if (!File.isEmpty()) readOnlyView(this, tr("통합 diff · 읽기 전용"), QString::fromUtf8(readReviewFile(File)));
        });
        Menu->addSeparator();
        auto* Save = Add("saveSession", tr("세션 저장 · 경로와 보기 설정…"), [this] {
            saveReview(this, "HyperCompare (*.hcsession)", QJsonDocument(ReviewSession()).toJson());
        });
        Add("openSession", tr("세션 다시 열기…"), [this] {
            const auto Path = QFileDialog::getOpenFileName(this, tr("세션 선택"), {}, "HyperCompare (*.hcsession)");
            if (Path.isEmpty()) return;
            const auto Session = QJsonDocument::fromJson(readReviewFile(Path)).object();
            OpenReviewSession(Session);
        });
        Menu->addSeparator();
        const auto Filter = QString("HyperCompare (*.hcsnapshot)");
        auto Read = [this, Filter]() {
            const auto File = QFileDialog::getOpenFileName(this, tr("스냅샷 선택"), {}, Filter);
            if (File.isEmpty()) return QJsonObject{};
            const auto Value = QJsonDocument::fromJson(readReviewFile(File)).object();
            if (Value["kind"] != "HyperCompareSnapshot1") throw Failure("InvalidSnapshot");
            return Value;
        };
        Add("compareOffline", tr("오프라인 스냅샷 두 개 비교…"), [this, Read] {
            const auto First = Read(); if (First.isEmpty()) return;
            const auto Second = Read(); if (Second.isEmpty()) return;
            readOnlyView(this, tr("스냅샷 · 읽기 전용"), CompareReviewSnapshots(First, Second));
        });
        for (int Side = 0; Side < 3; ++Side) {
            auto* Create = Add(QString("capture%1").arg(Side), tr("FILE %1 폴더 스냅샷 저장…").arg(Side + 1), [this, Side, Filter] {
                auto Value = snapshot(this, result_.directories_->at(Side), request_.directory_);
                saveReview(this, Filter, QJsonDocument(Value).toJson(QJsonDocument::Compact));
            });
            auto* Check = Add(QString("verify%1").arg(Side), tr("스냅샷과 FILE %1 폴더 비교…").arg(Side + 1), [this, Side, Read] {
                const auto Saved = Read(); if (Saved.isEmpty()) return;
                const auto Current = snapshot(this, result_.directories_->at(Side), request_.directory_);
                readOnlyView(this, tr("스냅샷 · 읽기 전용"), CompareReviewSnapshots(Saved, Current));
            });
            connect(Menu, &QMenu::aboutToShow, this, [this, Side, Create, Check] {
                const bool Ready = !busy() && result_.directories_ && result_.directoryComplete_ && int(result_.directories_->size()) > Side;
                Create->setVisible(Ready); Check->setVisible(Ready);
            });
        }
        connect(Menu, &QMenu::aboutToShow, this, [this, Table, Patch, Html, Save] {
            const bool Ready = !busy() && result_.completion_ == "Complete";
            Table->setEnabled(Ready && currentPair()); Patch->setEnabled(Table->isEnabled());
            Html->setEnabled(Ready && (result_.directories_ || currentPair()));
            Save->setEnabled(Html->isEnabled() && !merge_ && !request_.resourceLifetime_ && !dirty_);
        });
    }
}
