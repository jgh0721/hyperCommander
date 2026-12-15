#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
class QCheckBox;
class QLabel;
namespace fm::ui { class Tag; }

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QGroupBox>
DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui {
enum class AliasState { Available, Registered, Conflict, Error };
struct AliasStatus {
    AliasState state_;
    quint32 error_ = 0;
    bool installed_ = true, available_ = true;
};

class AliasBackend {
public:
    virtual ~AliasBackend() = default;
    virtual AliasStatus Read(const QString& Name, const QString& Program) = 0;
    virtual quint32 Change(const QString& Name, const QString& Program, bool Register, QWidget* Parent) = 0;
};

class OsIntegrationSettings final : public QGroupBox {
    Q_OBJECT
public:
    explicit OsIntegrationSettings(QWidget* Parent, AliasBackend* Backend);
    void Reload();
    QWidget* Apply();
signals:
    void Changed();
private:
    struct Row {
        QString name_, program_;
        QCheckBox* switch_;
        fm::ui::Tag* pending_;
        QLabel* status_;
        bool registered_ = false;
    };
    void render(Row& Item, const AliasStatus& Status, quint32 Error = 0);
    AliasBackend* backend_;
    QList<Row> rows_;
};
}
