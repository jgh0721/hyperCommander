#pragma once

/// UIs
#include "dialogShell.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QIcon>

namespace fm::ui { class WrapCheckBox; }

namespace hc::ui {

// 휴지통 하나( 또는 여러 드라이브 )에 든 항목의 개수와 크기. 크기는 지울 때 Windows 가 적어 둔 값이다.
struct RecycleTotals
{
    int files_ = 0, folders_ = 0;
    quint64 bytes_ = 0;
    int Items() const { return files_ + folders_; }
    // "파일 11개 · 폴더 2개 · 2.87 GB"
    QString Text() const;
};

struct RecycleEntry
{
    QString name_, size_;
    QIcon icon_;
    bool directory_ = false;
};

// 모두 복원: 원래 폴더가 남아 있는지와 같은 이름을 어떻게 할지 보여 준다.
class RecycleRestoreDialog final : public DialogShell
{
public:
    struct Request { QString place_; RecycleTotals totals_; int missingFolders_ = 0, unknown_ = 0; QString conflict_; };
    explicit RecycleRestoreDialog(const Request& Value, QWidget* Parent = nullptr);
    QString Conflict() const;
private:
    QComboBox* conflict_ = nullptr;
};

// 휴지통 안에서 지우기. 되돌릴 수 없으므로 언제나 묻는다.
class RecyclePurgeDialog final : public DialogShell
{
public:
    struct Request { QString place_; int count_ = 0; QList<RecycleEntry> entries_; QString original_; bool inside_ = false, others_ = false; };
    explicit RecyclePurgeDialog(const Request& Value, QWidget* Parent = nullptr);
};

// 비우기. 범위를 이 자리에서 바꿀 수 있다.
class RecycleEmptyDialog final : public DialogShell
{
public:
    struct Request { QString drive_; RecycleTotals here_, all_; bool everywhere_ = false; int unreadable_ = 0; };
    explicit RecycleEmptyDialog(const Request& Value, QWidget* Parent = nullptr);
    bool Everywhere() const;
private:
    QRadioButton* all_ = nullptr;
};

// 휴지통을 보고 있는 패널로 옮기기 = 휴지통으로 보내기.
class RecycleSendDialog final : public DialogShell
{
public:
    struct Request { QString source_, drive_, shown_; int count_ = 0; QList<RecycleEntry> entries_; bool visible_ = true; };
    explicit RecycleSendDialog(const Request& Value, QWidget* Parent = nullptr);
    bool AllowReadOnly() const;
private:
    fm::ui::WrapCheckBox* readOnly_ = nullptr;
};

// 같은 이름 처리 목록. 설정과 '모두 복원' 이 함께 쓴다.
void FillRecycleConflicts(QComboBox* Box, const QString& Current);

} // namespace hc::ui
