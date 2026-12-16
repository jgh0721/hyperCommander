#include "stdafx.h"
#include "mediaCandidates.hpp"

/// 모듈
#include "HyperCommanderBuiltInPlugin/HyperTag/core/providerRegistry.hpp"
#include "propsFormat.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include <ShlObj.h>
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCryptographicHash>
#include <QMap>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::index::content
{
    namespace
    {
        const QMap<QString, quint32>& extensions()
        {
            static const auto Table = [] {
                QMap<QString, quint32> Result;
                for (const auto& P : {tag::Audio, tag::Wic, tag::Tiny, tag::Raw, tag::Heif, tag::Video, tag::XmpReader}) {
                    for (const auto& Ext : QString::fromLatin1(P.extensions_).split(' ')) {
                        // 판독기나 저장 정책이 바뀐 확장자는 다음 대조에서 다시 읽는다.
                        QByteArray Seed = Ext.toLatin1() + ':' + QByteArray::number(props::Version);
                        for (const auto& Info : {tag::Audio, tag::Wic, tag::Tiny, tag::Raw, tag::Heif, tag::Video, tag::XmpReader})
                            if (Info.Accepts(Ext)) Seed += QByteArray(":") + Info.id_ + ':' + QByteArray::number(Info.version_);
                        Result.insert(Ext, QCryptographicHash::hash(Seed, QCryptographicHash::Sha256).toHex().first(8).toUInt(nullptr, 16) | 1u);
                    }
                }
                return Result;
            }();
            return Table;
        }
    }

    quint32 MediaFormat(QStringView Leaf)
    {
        const auto Dot = Leaf.lastIndexOf('.');
        if (Dot < 0 || Leaf.size() - Dot > 6) return 0;
        return extensions().value(Leaf.sliced(Dot + 1).toString().toLower());
    }

    bool MediaCandidate(QByteArrayView Leaf, quint32 Attributes)
    {
        // 오프라인 파일을 자동으로 내려받지 않는다. 크기는 범위 프로토콜이 제어한다.
        constexpr quint32 Skip = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE |
            0x00040000 | 0x00400000; // RECALL_ON_OPEN, RECALL_ON_DATA_ACCESS
        const auto Dot = Leaf.lastIndexOf('.');
        return !(Attributes & Skip) && Dot >= 0 && Leaf.size() - Dot <= 6 &&
            MediaFormat(QString::fromLatin1(Leaf.sliced(Dot))) != 0;
    }
}
