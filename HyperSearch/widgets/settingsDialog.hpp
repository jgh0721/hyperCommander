#pragma once

/// 모듈
#include "searchWindow.hpp"
#include "searchStyle.hpp"

/// 외부 라이브러리
#include <fmwidgets/SettingsWidgets.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCheckBox>
#include <QButtonGroup>
#include <QComboBox>
#include <QDialog>
#include <QScrollArea>
#include <QTableWidget>

namespace hc::search
{
    namespace settingsUi
    {
        QWidget* Card(QWidget* Parent, QString Name, QString Title, QRect Area,int Height = 40);
        QLabel* Label(QWidget* Parent, QString Text, QRect Area, int Size = 15, T Ink = T::Fg);
        void Field(QWidget* Parent, int Y, QString Text);
        BarButton* Button(QWidget* Parent, QString Name, QString Text, QRect Area, BarButton::Kind Look = BarButton::Normal);
        QComboBox* Combo(QWidget* Parent, QString Name, QRect Area, const QList<QPair<QString,QString>>& Items, const QString& Value);
        QTableWidget* Table(QWidget* Parent, QString Name, QRect Area, QStringList Titles, QList<int> Widths);
        void Cell(QTableWidget* Table, int Row, int Column, QString Value, T Ink = T::Fg);
        QCheckBox* Tick(QTableWidget* Grid,int Row,bool Enabled,bool Checked,QString Name);
        QButtonGroup* Segments(QWidget* Parent,QString Id,QRect Area,QStringList Titles,int Selected,int CellWidth = 0);
        QWidget* Chips(QWidget* Parent, const QStringList& Keys);
        QString PrettyKey(QString Key);
        QLineEdit* Find(QWidget* Parent, QString Name, QString Placeholder, QRect Area);
    }

    class SettingsDialog final : public QDialog
    {
        Q_OBJECT
    public:
        SettingsDialog(QWidget* Parent, WindowServices Services, QJsonObject Stats);
        void SelectPage(const QString& Name);
        const Preferences& Draft() const { return draft_; }

    signals:
        void applied();

    protected:
        void paintEvent(QPaintEvent*) override;
        void mousePressEvent(QMouseEvent*) override;
        void keyPressEvent(QKeyEvent*) override;
        bool eventFilter(QObject*,QEvent*) override;

    private:
        void generalPage(QWidget* Page);
        void searchPage(QWidget* Page);
        void completionPage(QWidget* Page);
        void keysPage(QWidget* Page);
        void aboutPage(QWidget* Page);
        void listPage(QWidget* Page);
        void fontPage(QWidget* Page);
        void dockPage(QWidget* Page);
        void lookPage(QWidget* Page);
        void updateList();
        void updateFonts();
        void updateLook();
        void refreshTheme();
        void updateFacets();
        void editGroups();
        void resizeColumn(int Index,int Width);
        QTableWidget *columns_ = nullptr, *areas_ = nullptr, *roles_ = nullptr, *facets_ = nullptr;
        bool refreshing_ = false;
        void apply(bool Close);
        void filter(const QString& Text);
        void updateGeneral();
        void refreshSaved(int Selection);
        void editSaved(bool Rename);
        void refreshKeys();
        void editKey(int Row,int Column);
        void keyChanged(QKeySequence Sequence);
        void assign(QString Sequence,bool Take);
        QJsonObject page(QString Name) const { return draft_.pages_[Name].toObject(); }
        void set(QString Page,QString Field,QJsonValue Value);
        QCheckBox* check(QWidget* Parent,QString Page,QString Field,QString Title,int Y,int Height = 32,bool Switch = false);
        QComboBox* choice(QWidget* Parent,QString Page,QString Field,QString Title,int Y,int Width,
            const QList<QPair<QString,QString>>& Items);
        void number(QWidget* Parent,QString Page,QString Field,QString Title,int Y,int Min,int Max,QString Unit = {});
        QList<QPair<QString,QString>> scopes() const;
        WindowServices services_;
        QJsonObject stats_;
        Preferences draft_;
        SettingsResult failure_;
        QHash<QString,QWidget*> pages_;
        QHash<QString,QAbstractButton*> nav_;
        QLineEdit *find_ = nullptr, *keySearch_ = nullptr;
        QLabel* footer_ = nullptr;
        QScrollArea* scroll_ = nullptr;
        QString current_, conflict_, pending_;
        QTableWidget *saved_ = nullptr, *keys_ = nullptr;
        fm::ui::KeyCaptureEdit* capture_ = nullptr;
        QWidget *keyCard_ = nullptr, *match_ = nullptr;
        int command_ = 1, keyColumn_ = 0, editing_ = 0;
    };
}
