#pragma once
#include <QByteArray>
namespace hc::remote
{
    inline bool PosixShell(QByteArray Name)
    {
        Name = Name.mid(Name.lastIndexOf('/') + 1);
        if (Name.startsWith('-'))
            Name.remove(0, 1);
        return Name == "sh" || Name == "bash" || Name == "dash" || Name == "ksh" || Name == "zsh" || Name == "ash";
    }
    inline QByteArray Quote(QByteArray Path)
    {
        if (!Path.startsWith('/') || Path.contains('\0'))
            return {};
        return "'" + Path.replace("'", "'\\''") + "'";
    }
    // sshd does not stop a command when its channel closes. File commands keep
    // stdin open while they run, so its end means that we cancelled or lost the
    // link. Stopping the last part of a pipeline ends the parts before it.
    // Then runs only after success. Error text would mix with the output.
    inline QByteArray Interruptible(const QByteArray &Pipeline, const QByteArray &Then = {})
    {
        return "exec 3>&1 9<&0 </dev/null 2>/dev/null; " + Pipeline +
               " & p=$!; (read -r x <&9; kill $p) >/dev/null 3>&1 & w=$!; wait $p; r=$?; kill $w; " +
               (Then.isEmpty() ? QByteArray() : "[ $r = 0 ] && " + Then + "; ") + "exit $r";
    }
} // namespace hc::remote
