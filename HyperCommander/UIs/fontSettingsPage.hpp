#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFont>
#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QWidget>
#include <functional>

class QComboBox;
class QFontComboBox;
class QGridLayout;
class QLabel;
class QSpinBox;

namespace hc::ui {
class FontPreview;
class FontSettingsPage final : public QWidget
{
    Q_OBJECT
public:
    explicit FontSettingsPage(QWidget* Parent);
    void Load(const QJsonObject& Fonts, const QJsonObject& General);
    QJsonObject Fonts(QJsonObject Current) const;
    void StoreGeneral(QJsonObject& General) const;
    std::function<void(const QFont&, const QFont&, int, bool)> onChanged_;

private:
    struct Choice {
        QFontComboBox* family_ = nullptr;
        QSpinBox* size_ = nullptr;
    };
    struct Area {
        QString key_;
        QComboBox* mode_;
        QLabel* family_;
        QLabel* size_;
    };
    struct Sample {
        int px_;
        bool bold_;
        QLabel* text_;
        QLabel* size_;
    };
    void addChoice(QGridLayout* Grid, int Row, const QString& Key, const QString& Title, const QStringList& Aliases);
    void addArea(QGridLayout* Grid, const QString& Key, const QString& Title, const QString& Hint,
        const QStringList& Modes, const QStringList& Values, const QStringList& Aliases);
    void refresh(bool Edited);
    QHash<QString, Choice> choices_;
    QList<Area> areas_;
    // 직접 지정 입력칸에 저장값이 있거나 이미 자동 값으로 채운 영역
    QSet<QString> seeded_;
    // 마지막으로 보인 자동 값(글꼴 · px). 처음 직접 지정으로 바꿀 때 시작값이다.
    QHash<QString, QPair<QFont, qreal>> inherited_;
    QList<Sample> samples_;
    QSpinBox* offset_ = nullptr;
    FontPreview* preview_ = nullptr;
    bool loading_ = false;
};
}
