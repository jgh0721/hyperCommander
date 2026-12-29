#pragma once

#include "imageWatermarkRepair.hpp"
#include <QElapsedTimer>
#include <QCache>
#include <QPointer>
#include <optional>

class ImageReadingTests;
class QPainter;
class QDialog;
class QMenu;
class QWidget;

namespace hc::document
{
class ImageReadingView;
class ImageWatermarkController final : public QObject
{
  public:
    explicit ImageWatermarkController(ImageReadingView *View);
    void Reset();
    int TabPolicy() const { return tabPolicy_; }
    void RestoreTabPolicy(int Policy);
    void Process();
    bool WaitForPage(int Page);
    void PaintFills(QPainter &Painter) const;
    void Trim();
    void Run(const QString &Id);
    QMenu *Menu(QWidget *Parent, std::optional<QPoint> Point = {}, bool Context = false);
    QString Label() const;
    QString Status(bool Detail = false) const;
    bool Reviewing() const { return draftPage_ >= 0; }
    // 지금의 규칙으로 저장할 그림을 고칠 도구. 고칠 수 없으면 비어 있고 Reason 에 까닭을 적는다.
    std::shared_ptr<ImageWatermarkCleaner> Cleaner(QString *Reason = nullptr);
    QImage Source(int Page, const QImage &Original) const;
    qint64 Version(int Page) const;

  private:
    friend class ::ImageReadingTests;
    using Mark = watermark::Mark;
    using Pattern = watermark::Pattern;
    using Target = watermark::Target;
    struct State
    {
        QHash<int, Pattern> applied_;
        QHash<int, Pattern> chapterRules_; // Explicit session scope, also checked when a page is opened later.
        QSet<int> automatic_;
        QSet<QString> excluded_;
        QJsonObject assigned_;
        bool blocked_ = false, paused_ = false;
    };
    struct Patch
    {
        qint64 source_;
        QImage image_;
        QList<QRect> filled_;
    };
    void learn();
    void survey();
    void study();
    void stopLearning();
    bool studied(int First) const;
    void renew(int First);
    bool surveyedBefore() const;
    bool adopt(const QList<Mark> &Found, bool Keep);
    void rememberUnrecognized(int Page);
    void readMarks();
    void saveMarks();
    void manageMarks();
    void fillChanged();
    bool fillReady() const;
    QString fillStatus() const;
    QList<int> workPages(QSet<int> &Visible) const;
    bool fits(int Page, qsizetype Bytes) const;
    bool hasApplied() const;
    void initialize();
    bool save();
    bool isPrivate() const;
    int chapter(int Page) const;
    QString identity(int Page) const;
    QString chapterKey(int Page) const;
    bool excluded(int Page) const;
    Target target(std::optional<QPoint> Point = {}) const;
    bool valid(const Target &Item) const;
    void refresh();
    void toggle(const Target &Item);
    void exclude(int Page, bool Chapter);
    void undo();
    void review(const Target &Item, bool Direct);
    void populate(QMenu *Menu, const Target &Item);
    void report();
    void manage();
    void notify(const QString &Text);
    bool eventFilter(QObject *Object, QEvent *Event) override;

    ImageReadingView *view_;
    State state_;
    std::optional<State> undo_;
    bool initialized_ = false, private_ = false, busy_ = false, compare_ = false, storeOk_ = true;
    int defaultStrength_ = 90;
    QCache<int, Pattern> stamps_{4};
    int tabPolicy_ = -1; // Only explicit per-tab choices follow sibling volumes.
    int policy_ = 0, preferred_ = -1, draftPage_ = -1;
    quint64 serial_ = 0;
    QPointer<QDialog> dialog_;
    Pattern draft_;
    QJsonObject store_;
    QString path_, bookId_, message_;
    QList<Pattern> profiles_;
    QHash<int, Pattern> proposals_;
    QHash<int, QString> reasons_;
    QHash<int, qint64> checked_;
    QHash<int, int> sampleCount_;
    mutable QCache<int, Patch> patches_{128 * 1024};
    std::stop_source stop_, learningStop_, pageStop_;
    int workingPage_ = -1, learnedCount_ = 0;
    bool learning_ = false, independent_ = false, marksOk_ = true, showFills_ = false;
    // 책 전체를 읽을 수 있는지, 이 책을 훑었는지, 훑는 중인지
    bool whole_ = false, surveyed_ = false, surveying_ = false;
    static constexpr int SurveyVersion = 3; // 훑는 방식이 바뀌면 올려 다시 훑게 한다.
    // 여러 화를 묶은 책은 읽는 화와 그다음 화를 따로 배운다. 배우는 단위의 첫 쪽들, 배운 단위의 표식, 지금 배우는 단위
    QList<int> lessons_;
    QHash<int, QStringList> learned_;
    int lesson_ = -1;
    QSet<int> stale_; // 표식을 새로 배워 다시 고칠 쪽. 끝날 때까지는 전에 고친 그림을 보인다.
    QJsonArray surveys_;
    QString marksPath_;
    QJsonObject markStore_;
    QHash<QString, QJsonObject> encoded_;
    QList<Mark> marks_;
    QHash<QString, bool> choices_;
    QSet<QString> seen_;
    QSet<int> candidates_, corrected_, postponed_;
    QList<watermark::MarkSample> samples_, recent_;
    QSet<int> observed_;
    int unmatched_ = 0, interval_ = 12, attempts_ = 0;
    QHash<int, QElapsedTimer> waiting_;
    std::shared_ptr<ImageFiller> filler_;
    std::function<bool()> ready_;
};
}
