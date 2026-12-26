// Qt Quick 桌面端入口：创建 QML 引擎，把 GameBridge 以上下文属性 game 暴露给
// QML。
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QUrl>

#include "ui/game_bridge.hpp"

int main(int argc, char *argv[]) {
  QGuiApplication app(argc, argv);
  app.setApplicationName(QStringLiteral("qgame"));
  app.setOrganizationName(QStringLiteral("qgame"));

  // 先构造桥接层再构造引擎：退出时引擎先销毁（QML 释放对 game
  // 的引用），桥接层最后析构。
  GameBridge bridge;
  QQmlApplicationEngine engine;
  engine.rootContext()->setContextProperty(QStringLiteral("game"), &bridge);
  engine.load(QUrl(QStringLiteral("qrc:/ui/Main.qml")));
  if (engine.rootObjects().isEmpty())
    return 1;
  return app.exec();
}
