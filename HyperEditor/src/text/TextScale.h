#pragma once

#include <QtGlobal>

namespace hc::text
{
    // Which features a document keeps depends on its UTF-8 size. The editor, its minimap and the reST and Markdown
    // workspaces ask here, so one document never has two answers.
    enum class Tier
    {
        Normal,
        Large, // no wrapping, folding, outline or language server unless the user turns one on
        Huge,  // additionally no syntax colors: Scintilla keeps no style bytes for it
    };

    struct Scale
    {
        qint64 large_ = 256LL * 1024 * 1024;
        qint64 huge_ = 1024LL * 1024 * 1024;
        // Largest document the editor opens or grows to.
        qint64 maximum_ = 5LL * 1024 * 1024 * 1024;
        // Line numbers stay int in the editor, its scroll bar and the language servers.
        qint64 lines_ = 0x7FFFFFFFLL;
        // A selection larger than this is refused by the clipboard: Windows and most receivers fail on it.
        qint64 clipboard_ = 1024LL * 1024 * 1024;
        // Scintilla lays out a whole line for every key and paint. Longer lines open as read-only parts.
        qint64 longLine_ = 8LL * 1024 * 1024;
        qint64 longLinePart_ = 1024LL * 1024;
        // Up to this length the user may still edit the line as it is.
        qint64 editableLine_ = 64LL * 1024 * 1024;
        // Quick view shows only the beginning of files from this size on.
        qint64 confirm_ = 32LL * 1024 * 1024;
        qint64 prefix_ = 2LL * 1024 * 1024;
        // The caret may move through brackets this far apart before matching gives up.
        qint64 brace_ = 4LL * 1024 * 1024;
        // Larger selections are counted in idle time.
        qint64 selectionCount_ = 1024LL * 1024;
        // Free bytes on the temporary volume; negative asks the volume.
        qint64 scratchFree_ = -1;

        Tier TierOf(qint64 Bytes) const { return Bytes >= huge_ ? Tier::Huge : Bytes >= large_ ? Tier::Large : Tier::Normal; }
        // Tests lower the limits; the product never changes them.
        static Scale& Current()
        {
            static Scale Instance;
            return Instance;
        }
    };
}
