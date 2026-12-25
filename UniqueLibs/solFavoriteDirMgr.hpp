#pragma once

#include "concurrent/cmnSingleton.hpp"
#include "cmnTypeDefs.hpp"
#include <optional>

class CFavoriteDirMgr : public ISettings
{
    Q_OBJECT
public:

    struct TyFavoriteDir
    {
        QString                     Name;
        QString                     Command;
        QString                     Path;
    };

    enum TyEnDrivesOn { DRIVES_ON_NONE, DRIVES_ON_TOP, DRIVES_ON_BOTTOM };

public:

    qsizetype                       GetCount() const;
    QVector< QString >              GetNames() const;
    TyFavoriteDir                   GetItem( qsizetype Idx ) const;
    TyFavoriteDir                   GetItem( const QString& Name ) const;
    void                            SetItem( TyFavoriteDir Item );
    void                            RemoveItem( const QString& Name );
    TyEnDrivesOn                    GetDrivesOn() const;
    void                            SetDrivesOn( TyEnDrivesOn DrivesOn );

    bool                            ApplyConfiguration( QVector<TyFavoriteDir> Items, TyEnDrivesOn DrivesOn );

    /// Ctrl+G 연결 묶음의 위치를 드라이브 및 셸 경로와 별도로 보관한다.
    TyEnDrivesOn GetConnectionsOn() const { return connectionsOn_; }
    TyEnDrivesOn GetShellPathsOn() const { return shellPathsOn_; }
    QStringList GetShellPaths() const { return shellPaths_; }
    struct TyShellPath { QString Id; QString Name; };
    static QVector<TyShellPath> ShellPathChoices();
    static QString ResolveShellPath(const QString& Id);
    bool ApplyConfiguration(QVector<TyFavoriteDir> Items, TyEnDrivesOn DrivesOn, TyEnDrivesOn ShellPathsOn, QStringList ShellPaths,
                            std::optional<TyEnDrivesOn> ConnectionsOn = {});
    void                            ConstructDirMenu( QMenu* Menu );

public slots:
    void                            OnConfigure( bool checked = false );

signals:
    void                            NotifyAppendCurrentPath();

protected:
    bool                            doRefresh() override;
    bool                            doSaveSettings() override;

private:
    void createShellPaths(QMenu* Menu);
    // 프로세스·서비스 보기로 가는 하위 메뉴
    void createSystemTools( QMenu* Menu );
    TyEnDrivesOn connectionsOn_ = DRIVES_ON_BOTTOM;
    TyEnDrivesOn shellPathsOn_ = DRIVES_ON_NONE;
    QStringList shellPaths_;
    void                            createDrives( QMenu* Menu );

    TyEnDrivesOn                    drivesOn_ = DRIVES_ON_NONE;
    QVector< TyFavoriteDir >        vecItems_;
};

using TyStFavoriteDirMgr = nsCmn::nsConcurrent::TSingleton< CFavoriteDirMgr >;
