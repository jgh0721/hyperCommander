#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/books/core/library.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>
#include <QIcon>
#include <QWidget>

namespace hc::books::ui
{
    enum class Action
    {
        Select,
        Resume,
        Preview,
        Separate,
        OpenFolder,
        Edit,
        DeleteFile,
        AddFolder,
        Settings,
        CancelScan,
        Retry,
        Locate,
        ChooseFile,
        ReadPartial,
        AddNetworkFolder
    };

    struct Selection
    {
        QString workId_, volumeId_;
    };

    struct ShelfState
    {
        Query query_;
        Selection selection_;
        View view_ = View::Cover;
        Layout layout_ = Layout::Both;
        bool grouped_ = true;
        bool treeVisible_ = true;
        bool follow_ = false;
        int scroll_ = 0;
    };

    class BookPage : public QWidget
    {
        Q_OBJECT

      public:
        using QWidget::QWidget;
        virtual void SetCover( const QString& Key, const QImage& Image ) = 0;

      signals:
        void actionRequested( Action Command, Selection Target );
        void changeRequested( Change Value );
        void coverRequested( Cover Value );
        void statusChanged( QString Left, QString Right );
    };

    class ShelfPage : public BookPage
    {
        Q_OBJECT

      public:
        using BookPage::BookPage;
        virtual void SetSuggestions( const QList<FolderSuggestion>& Folders ) = 0;
        virtual void SetListing( const Listing& Value ) = 0;
        virtual void SetSettings( const Settings& Value ) = 0;
        virtual void SetScanStatus( const ScanStatus& Status ) = 0;
        virtual void Restore( const ShelfState& Value ) = 0;
        [[nodiscard]] virtual ShelfState Capture() const = 0;
        virtual void SetFollow( bool Enabled ) = 0;
        virtual void SetLayout( Layout Value ) = 0;
        virtual void SetSearch( const QString& Text ) = 0;

      signals:
        void retryRequested( QString Path );
        void previewRequested( Folder Value );
        void foldersRequested( QList<Folder> Folders );
        void queryRequested( Query Value );
        void layoutRequested( Layout Value );
        void followChanged( bool Enabled );
    };

    class BookInfoPage : public BookPage
    {
        Q_OBJECT

      public:
        using BookPage::BookPage;
        virtual void SetWork( const Work& Value, const QString& VolumeId, const QList<Shelf>& Shelves ) = 0;
    };

    class SettingsPage : public QWidget
    {
        Q_OBJECT

      public:
        using QWidget::QWidget;
        virtual void SetSettings( const Settings& Value, const Paths& Locations, qint64 CoverBytes ) = 0;
        [[nodiscard]] virtual Settings Capture() const = 0;
        virtual void SetScanStatus( const ScanStatus& Status ) = 0;
        virtual void SetFolderCounts( const QHash<QString, int>& Counts ) = 0;
        virtual void SetCoverBytes( qint64 Bytes ) = 0;

      signals:
        void edited();
        void openFolderRequested( QString Path );
        void requestSubmitted( Request Value );
    };

    class MetadataDialog : public QDialog
    {
        Q_OBJECT

      public:
        using QDialog::QDialog;

      signals:
        void changeRequested( Change Value );
    };

    class FolderDialog : public QDialog
    {
        Q_OBJECT

      public:
        using QDialog::QDialog;
        virtual void SetPreview( const ScanStatus& Status ) = 0;

      signals:
        void previewRequested( Folder Value );
        void folderAccepted( Folder Value );
    };

    class ErrorPage : public BookPage
    {
        Q_OBJECT

      public:
        using BookPage::BookPage;

      signals:
        // 같은 스레드에서 즉시 처리한다. 슬롯이 반환되면 암호를 지운다.
        void unlockRequested( Selection Target, const QString& Password, bool Save );
    };

    // open()으로 열며 닫을 때 자동으로 삭제된다.
    [[nodiscard]] MetadataDialog* CreateMetadataDialog( QWidget* Parent, const Volume& Part, const QStringList& KnownGenres = {} );
    [[nodiscard]] QIcon KindIcon( Kind Type, const QWidget* Context );
    [[nodiscard]] QIcon ShelfIcon( const QWidget* Context );
    [[nodiscard]] FolderDialog* CreateFolderDialog( QWidget* Parent, const Folder& Initial = {}, bool Editing = false );
    [[nodiscard]] ErrorPage* CreateErrorPage( QWidget* Parent, const QString& WorkId, const Volume& Value );
    // 오른쪽 패널 탭 줄에는 선택 따라가기와 배치 단추만 얹는다.
    [[nodiscard]] QWidget* CreateLayoutBar( QWidget* Parent, ShelfPage* Shelf );
    [[nodiscard]] ShelfPage* CreateShelfPage( QWidget* Parent );
    [[nodiscard]] BookInfoPage* CreateBookInfoPage( QWidget* Parent );
    [[nodiscard]] SettingsPage* CreateSettingsPage( QWidget* Parent );
}
