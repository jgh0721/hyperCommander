#pragma once

class QObject;

namespace hc::settings { class Repository; }

namespace hc::packages
{
    // Verifies the built-in viewer, its web helpers and the approved viewer plugins once in the background.
    // Later helper starts reuse the result. Strict verifies them on every start.
    void ConfigureViewerVerification(QObject* Owner, settings::Repository& Settings, bool Strict);
}
