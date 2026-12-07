import QtQuick
import QtQuick.Window
import QtWebEngine

Window {
    width: 1280
    height: 800
    visible: true
    title: "HyperCommander Office PoC"
    WebEngineView {
        anchors.fill: parent
        url: "http://127.0.0.1:41872/"
    }
}
