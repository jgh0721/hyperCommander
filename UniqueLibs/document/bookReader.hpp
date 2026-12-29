#pragma once

/// 고유 라이브러리
#include "bookSession.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTimer>
#include <QWidget>

class QLabel;
class QSlider;
class QAbstractButton;

namespace hc::document
{
    class DocumentViewPane;
    class BookReader final : public QObject
    {
    public:
        explicit BookReader(DocumentViewPane* Pane);
        ~BookReader() override;
        bool Configure(const QJsonObject& Config);
        void Acknowledge(const QJsonObject& Value);
        QJsonObject Snapshot();
        static BookReader* From(DocumentViewPane* Pane);
        bool HostKey(QWidget* Focus, QKeyEvent* Key);
        bool HostCommand(const QString& Id);
        void Step(int Direction);
        void SetFullscreen(bool On);
        void Arrange();
        bool TurnEnd();
        bool DismissEnd();
        QString LayoutText() const;
    private:
        bool eventFilter(QObject* Target, QEvent* Event) override;
        void updateState();
        void restore();
        void publish();
        void build();
        void buildToolbar();
        void updateControls();
        void complete();
        void showEnd();
        void externalStep(int Direction);
        bool cardInput(QObject* Target, QEvent* Event);
        void showDamage();
        void rate(int Rating);
        void action(const QString& Id, QWidget* Button);
        void clearCard();
        bool webtoon() const;
        bool privateReading() const;
        bool hasNext(int Direction) const;
        void push(QLatin1StringView Action, QJsonObject Value = {});

        DocumentViewPane* pane_;
        book::Session session_;
        QJsonObject state_, epubShortcuts_;
        QTimer refresh_;
        QString kind_, error_;
        int readable_ = 0, rating_ = 0;
        bool restoring_ = false, damaged_ = false, partial_ = false, atEnd_ = false, finished_ = false;
        bool fullscreen_ = false, rtl_ = false, changing_ = false, shownWebtoon_ = false;
        bool transientRequested_ = false;
        bool autoStepped_ = false;
        QAbstractButton* primary_ = nullptr;
        qint64 locateSerial_ = -1;
        QWidget *top_ = nullptr, *bottom_ = nullptr, *card_ = nullptr;
        QAbstractButton *left_ = nullptr, *right_ = nullptr;
        QLabel *leftText_ = nullptr, *rightText_ = nullptr;
        QSlider* slider_ = nullptr;
    };
}
