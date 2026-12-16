#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtWidgets>

DECLARE_CMNLIBSV2_NAMESPACE

namespace fm::ui { class DialogHeader; }

namespace hc::ui {
class SettingsSearch final : public QWidget {
    Q_OBJECT
public:
    static constexpr int NoticeRole = Qt::UserRole + 100;
    SettingsSearch(QStackedWidget* Stack, QListWidget* Navigation, QLineEdit* Search, QLabel* Count);
    void SelectPage(QWidget* Page);
    void Reveal(QWidget* Target);
    QStringList IndexedNames() const;

protected:
    bool eventFilter(QObject* Object, QEvent* Event) override;

private:
    enum class Kind { Setting, Button, Note };
    struct Entry {
        int page_;
        QString name_, path_, tip_;
        QStringList choices_, aliases_;
        QPointer<QWidget> target_;
        Kind kind_ = Kind::Setting;
    };
    struct Hit {
        int index_, score_;
        int start_ = -1, length_ = 0;
        QString reason_;
    };
    void buildIndex();
    void updateResults(const QString& Text, int Composing = -1);
    void activate(QListWidgetItem* Item);
    void filterPage(QWidget* Page, const QString& Query);
    QList<Hit> find(const QString& Query, int Composing) const;
    QStackedWidget* stack_;
    QListWidget* navigation_;
    QLineEdit* search_;
    QLabel* count_;
    fm::ui::DialogHeader* header_;
    QListWidget* results_;
    QWidget* empty_;
    QShortcut* escape_;
    QPointer<QWidget> previous_;
    QList<Entry> entries_;
};
}
