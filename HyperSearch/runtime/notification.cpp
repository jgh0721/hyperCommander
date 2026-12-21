#include "stdafx.h"
#include "backgroundController.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.UI.Notifications.h>

namespace hc::search
{
    QString Notification::Xml() const
    {
        QString Payload;
        QXmlStreamWriter Writer(&Payload);
        Writer.writeStartElement("toast");
        Writer.writeStartElement("visual");
        Writer.writeStartElement("binding");
        Writer.writeAttribute("template", "ToastGeneric");
        Writer.writeTextElement("text", title_);
        Writer.writeTextElement("text", body_);
        Writer.writeEndElement();
        Writer.writeEndElement();
        Writer.writeStartElement("actions");
        Writer.writeEmptyElement("action");
        Writer.writeAttribute("content", action_);
        Writer.writeAttribute("arguments", "settings");
        Writer.writeAttribute("activationType", "foreground");
        Writer.writeEndElement();
        Writer.writeEndElement();
        return Payload;
    }

    bool ShowNotification(const Notification& Notice, QObject* Context, std::function<void()> Activate)
    {
        using namespace winrt::Windows::UI::Notifications;
        // Windows가 앱 알림 ID를 받아들이지 않으면 호출자가 트레이 기본 알림으로 전달한다.
        try {
            winrt::Windows::Data::Xml::Dom::XmlDocument Xml;
            Xml.LoadXml(winrt::hstring(Notice.Xml().toStdWString()));
            ToastNotification Toast(Xml);
            Toast.Activated([Guard = QPointer<QObject>(Context), Activate](auto&&, auto&&) {
                if (auto* App = QCoreApplication::instance())
                    QMetaObject::invokeMethod(App, [Guard, Activate] { if (Guard) Activate(); }, Qt::QueuedConnection);
            });
            auto Notifier = ToastNotificationManager::CreateToastNotifier(L"HyperSearch");
            Notifier.Show(Toast);
            return true;
        } catch (const winrt::hresult_error&) {
            return false;
        }
    }
}
