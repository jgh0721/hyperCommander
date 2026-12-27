#pragma once

/// 모듈

/// UIs
#include "dialogShell.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/productDefaults.hpp"

/// 공통 라이브러리
#include "commonLibs/operations/fileOperation.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QRadioButton>

namespace hc::ui
{
    // 패널 복사 창과 이력의 꺼내기 창에서 똑같이 해석해야 하는 선택.
    struct GitCopyDialog
    {
        QString date_, conflict_;
        bool filtered_ = false, parents_ = false, background_ = false, rename_ = false;

        static void SetDefaultConflict(FileOperationDialog& Dialog)
        {
            auto* Policy = Dialog.findChild<QComboBox*>("hc.operation.conflict");
            if (!Policy) return;
            const auto Name = settings::AppSettings().Read(settings::Section::Options).toObject()["fileConflict"]
                .toString(defaults::DefaultValue("options/fileConflict").toString());
            Policy->setCurrentIndex(qMax(0, Policy->findData(Name)));
        }

        static GitCopyDialog Read(const FileOperationDialog& Dialog)
        {
            const auto* Date = Dialog.findChild<QComboBox*>("hc.git.date");
            const auto* Filter = Dialog.findChild<QRadioButton*>("hc.git.filtered");
            return {Date ? Date->currentData().toString() : QString{}, Dialog.Conflict(),
                Filter && Filter->isChecked(), Dialog.CreateParents(), Dialog.Background(), Dialog.TargetIsName()};
        }

        static void Apply(operations::FileOperationRequest& Request, const QString& Conflict, bool Parents)
        {
            using Policy = operations::ConflictPolicy;
            Request.conflict_ = Conflict == "replace" ? Policy::Replace : Conflict == "skip" ? Policy::Skip : Policy::Ask;
            Request.createParents_ = Parents;
        }

        static void UseTargetName(operations::FileOperationRequest& Request)
        {
            const QFileInfo Target(QString::fromStdString(Request.destination_.root_));
            Request.destinationName_ = Target.fileName().toStdString();
            Request.destination_.root_ = QDir::toNativeSeparators(Target.absolutePath()).toStdString();
        }
    };
}
