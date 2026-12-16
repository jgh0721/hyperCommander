#pragma once
#include <QFileInfo>
#include <QRegularExpression>

namespace hc::tag::online
{
    struct Estimate {
        QString title_,year_;
        int season_=0,episode_=0;
        QStringList ignored_;
        bool personal_=false;
    };
    inline Estimate Guess(const QString& File)
    {
        const auto Name=QFileInfo(File).completeBaseName();
        Estimate Result;
        // Month-stamped home videos and camera rolls have no reliable lookup title.
        const auto Parts=QString(Name).replace('_',' ');
        static const QRegularExpression Personal(R"((?:^|[\s.])(?:19|20)\d\d[-.](?:0[1-9]|1[0-2])(?:[-.]\d\d)?$|^(?:IMG|VID|MOV|DSC)[ _-]\d+)",QRegularExpression::CaseInsensitiveOption);
        Result.personal_=Personal.match(Parts).hasMatch();
        if (Result.personal_) return Result;
        static const QRegularExpression Token(R"((?:^|[\s.(\-])(?:(19\d{2}|20\d{2})|S(\d{1,2})E(\d{1,3})|((?:720|1080|2160)p|WEB-DL|BluRay|HEVC|x26[45]))\b)",
            QRegularExpression::CaseInsensitiveOption);
        auto It=Token.globalMatch(Parts);
        auto End=Parts.size();
        while (It.hasNext()) {
            const auto M=It.next();
            End=qMin(End,M.capturedStart());
            if (M.hasCaptured(1)) Result.year_=M.captured(1);
            if (M.hasCaptured(2)) {
                Result.season_=M.captured(2).toInt();
                Result.episode_=M.captured(3).toInt();
            }
            if (M.hasCaptured(4)) Result.ignored_.append(M.captured(4));
        }
        Result.title_=Parts.left(End).replace('.',' ').simplified();
        return Result;
    }
}
