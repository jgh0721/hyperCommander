#pragma once

/// 고유 라이브러리
#include "workspaceModel.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>

#include <optional>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace hc::ui::workspace {
class CIconButton;
class KeyLabel;
class TemplateCard;
class TextLabel;

enum class Template { Files, Git, Terminal, Document, Empty, Duplicate, Books };

struct ConnectionChoice { QString id_, title_, icon_; };

struct CreateOptions {
    bool                     gitAvailable_ = false;         // 거짓이면 Git 틀을 보이지 않는다
    int                      nextNumber_ = 0;               // 다음 빈 번호. 아홉 개가 찼으면 0
    QString                  homeFolder_;
    QStringList              usedNames_, recentRepositories_, recentFolders_;
    QList<ConnectionChoice>  connections_;                  // 이 PC 는 빼고
    QStringList              bookFolders_;
    std::optional<Entry>     current_;                      // '지금 것 복제'의 바탕. 없으면 그 틀을 보이지 않는다
};

// 만들 것. 패널과 탭은 받는 쪽이 만든다.
struct CreateRequest {
    Template kind_ = Template::Files;
    QString  name_, icon_;
    QString  folder_;                 // Files: 두 패널의 폴더, Git: 저장소, Document: 폴더, Empty: 홈
    QString  connection_;             // Terminal: ConnectionChoice::id_
    bool     withFiles_ = false;      // Git: 저장소 폴더의 파일 목록을 둘째 탭으로 함께 연다
    QStringList bookFolders_;
    bool     resumeLast_ = false;
    QString  source_;                 // Duplicate: 바탕 워크스페이스의 id
};

// 새 워크스페이스(시안 NewWs). exec() 나 open() 뒤 accepted 이면 Result() 를 쓴다.
class CWorkspaceCreateDialog final : public QDialog {
    Q_OBJECT
public:
    explicit CWorkspaceCreateDialog(const CreateOptions& Options, QWidget* Parent = nullptr);
    void           Choose(Template Kind);
    CreateRequest  Result() const;
    void           accept() override;

private:
    void           fill(Template Kind);
    void           follow();                                // 이름을 직접 고치기 전에는 틀과 폴더를 따라간다
    void           check();
    void           recent();
    void           browse();
    QString        freeName(const QString& Wanted) const;

    CreateOptions         options_;
    Template              kind_ = Template::Files;
    bool                  named_ = false, pictured_ = false;
    QButtonGroup*         cards_ = nullptr;
    QLineEdit*            name_ = nullptr;
    CIconButton*          icon_ = nullptr;
    QWidget*              folderRow_ = nullptr;
    TextLabel*            folderLabel_ = nullptr;
    QLineEdit*            folder_ = nullptr;
    QPushButton*          recent_ = nullptr;
    QWidget*              connectionRow_ = nullptr;
    QComboBox*            connection_ = nullptr;
    QWidget*              withRow_ = nullptr;
    QCheckBox*            with_ = nullptr;
    QCheckBox*            resume_ = nullptr;
    QCheckBox*            bookFiles_ = nullptr;
    TextLabel*            hint_ = nullptr;
    QString               defaultHint_;
    quint64               validation_ = 0;
    bool                  checking_ = false;
    QPushButton*          accept_ = nullptr;
    QHash<int, QString>   folders_;                         // 틀마다 적어 둔 폴더. 틀을 오가도 남는다
};

// 이름과 그림 바꾸기.
class CWorkspaceRenameDialog final : public QDialog {
    Q_OBJECT
public:
    CWorkspaceRenameDialog(const Entry& Value, QWidget* Parent = nullptr);
    QString  Name() const;
    QString  Icon() const;

private:
    QLineEdit*   name_ = nullptr;
    CIconButton* icon_ = nullptr;
};
}
