#pragma once
#include <QDir>
#include <QRegularExpression>
#include <QtCore/qt_windows.h>

namespace hc::index
{
    class ScopeRules
    {
    public:
        ScopeRules(const QStringList& Rules, bool Hidden, unsigned Threads)
            : hidden_(Hidden), threads_(Threads == 0 ? 16 : Threads)
        {
            for (const auto& Value : Rules) {
                auto Pattern = QDir::fromNativeSeparators(Value.trimmed());
                if (Pattern.isEmpty()) continue;
                if (!Pattern.contains('*') && !Pattern.contains('?') && !Pattern.contains('/')) {
                    names_.append(Pattern);
                } else if (QDir::isAbsolutePath(Pattern) && !Pattern.contains('*') && !Pattern.contains('?')) {
                    paths_.append(QDir::cleanPath(Pattern));
                } else {
                    const auto Wild = QRegularExpression::wildcardToRegularExpression(Pattern, QRegularExpression::NonPathWildcardConversion);
                    patterns_.append(QRegularExpression(Wild, QRegularExpression::CaseInsensitiveOption));
                }
            }
        }
        bool Excludes(const QString& Path, const QString& Name, quint32 Attributes, bool CheckAncestors) const
        {
            if (!hidden_ && (Attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) return true;
            if (names_.contains(Name, Qt::CaseInsensitive)) return true;
            for (const auto& Rule : paths_)
                if (!Path.compare(Rule, Qt::CaseInsensitive) || Path.startsWith(Rule + '/', Qt::CaseInsensitive)) return true;
            auto Current = Path;
            for (;;) {
                for (const auto& Pattern : patterns_) if (Pattern.match(Current).hasMatch()) return true;
                if (!CheckAncestors) break;
                const auto Slash = Current.lastIndexOf('/');
                if (Slash < 2) break;
                Current.truncate(Slash);
                if (names_.contains(Current.section('/', -1), Qt::CaseInsensitive)) return true;
            }
            return false;
        }
        unsigned Threads() const { return threads_; }
    private:
        QStringList names_, paths_;
        QList<QRegularExpression> patterns_;
        bool hidden_;
        unsigned threads_;
    };
}
