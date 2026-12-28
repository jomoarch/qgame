// Qt Quick 界面集成测试：真实起一个 GameServer，用 GameBridge + Main.qml
// 当作玩家 Alice， 再用一个 GameSession 当作对手 Bob，通过键盘 /
// 鼠标事件驱动棋盘界面并断言：
//   * 键盘走子、相邻对方中转（先到对方格再到落点）、跳回原位撤回；
//     跳跃按标准规则：直跳畅通时只能直跳，被墙或边界挡住时才可斜跳；
//   * 空格切换移动/放板子、T
//   切换横竖、鼠标最近十字点预览（绿=可行/红=不可行）与放置；
//   * 蓝/橙墙归属、认输、重开重置（模式/朝向/棋盘）；
//   * 离线双人：顶栏入口、随机先手、同键位轮流走子、颜色/高亮跟随回合、离线放墙与退出；
//   * 并输出各阶段截图（build-ui/shots）。
#include <QtTest>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QPointF>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWindow>

#include <functional>
#include <memory>

#include "client/game_session.hpp"
#include "server/game_server.hpp"
#include "ui/game_bridge.hpp"

template <typename F> static bool waitFor(F cond, int timeoutMs = 5000) {
  QElapsedTimer t;
  t.start();
  while (t.elapsed() < timeoutMs) {
    if (cond())
      return true;
    QTest::qWait(15);
  }
  return cond();
}

static QPoint pawnAt(GameBridge &g, int seat) {
  const QVariantList pawns = g.board().value(QStringLiteral("pawns")).toList();
  const QVariantList p = pawns.value(seat).toList();
  return QPoint(p.value(0).toInt(), p.value(1).toInt());
}

// 沿可视树查找对象（ListView / Repeater 的 delegate 不一定挂在窗口的 QObject
// 子树下）
static QQuickItem *findByObjectName(QQuickItem *root, const QString &name) {
  if (!root)
    return nullptr;
  if (root->objectName() == name)
    return root;
  const QList<QQuickItem *> kids = root->childItems();
  for (QQuickItem *c : kids) {
    if (QQuickItem *r = findByObjectName(c, name))
      return r;
  }
  return nullptr;
}

static QVariantList wallsOf(GameBridge &g) {
  return g.board().value(QStringLiteral("walls")).toList();
}

// 与 BoardView.qml 保持一致的几何换算
struct Geom {
  double S, pad, gap, cell, wt;
  explicit Geom(QQuickItem *bv) {
    S = qMin(bv->width(), bv->height());
    pad = S * 0.040;
    gap = S * 0.0185;
    cell = (S - 2 * pad - 8 * gap) / 9.0;
    wt = qMax(4.0, gap * 0.74);
  }
  QPointF cellCenter(int x, int y) const {
    return QPointF(pad + x * (cell + gap) + cell / 2.0,
                   pad + y * (cell + gap) + cell / 2.0);
  }
  QPointF cross(int x, int y) const {
    return QPointF(pad + x * (cell + gap) + cell + gap / 2.0,
                   pad + y * (cell + gap) + cell + gap / 2.0);
  }
};

class UiTest : public QObject {
  Q_OBJECT

private:
  std::unique_ptr<server::GameServer> server_;
  quint16 port_ = 47821;
  QString shotDir_;
  QString iniPath_;

  void shot(QQuickWindow *win, const QString &name) {
    const QImage img = win->grabWindow();
    QVERIFY2(!img.isNull(), qPrintable(name));
    QVERIFY2(img.save(shotDir_ + QLatin1Char('/') + name), qPrintable(name));
    qInfo().noquote() << "saved shot" << name << img.size();
  }

  // 把局部坐标点转换到窗口坐标后发送鼠标移动
  void moveTo(QQuickWindow *win, QQuickItem *bv, const QPointF &local) {
    const QPoint pt = bv->mapToScene(local).toPoint();
    QTest::mouseMove(win, pt);
    QTest::qWait(80);
  }
  void clickAt(QQuickWindow *win, QQuickItem *bv, const QPointF &local) {
    const QPoint pt = bv->mapToScene(local).toPoint();
    QTest::mouseMove(win, pt);
    QTest::qWait(50);
    QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, pt);
    QTest::qWait(40);
  }

  // 键盘优先走真实窗口事件；若平台无法激活窗口则直接发给棋盘项（同样走 Keys
  // 处理链）
  void pressKey(QQuickWindow *win, QQuickItem *bv, Qt::Key key) {
    if (win->activeFocusItem() == bv) {
      QTest::keyClick(win, key);
    } else {
      QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
      QCoreApplication::sendEvent(bv, &press);
      QKeyEvent rel(QEvent::KeyRelease, key, Qt::NoModifier);
      QCoreApplication::sendEvent(bv, &rel);
    }
    QTest::qWait(30);
  }

private slots:
  void initTestCase() {
    shotDir_ = QDir(QCoreApplication::applicationDirPath())
                   .filePath(QStringLiteral("shots"));
    QDir().mkpath(shotDir_);
    iniPath_ = QDir(QCoreApplication::applicationDirPath())
                   .filePath(QStringLiteral("qgame_settings.ini"));
    QFile::remove(iniPath_); // 避免旧设置自动连接干扰
  }

  void cleanupTestCase() { QFile::remove(iniPath_); }

  void fullFlow() {
    // 1) 起服务器（端口被占就依次往后试）
    server_ = std::make_unique<server::GameServer>();
    // 固定先手为座位 0（Alice），让下面按固定顺序的键盘/鼠标脚本可复现
    server_->set_first_seat_override(0);
    std::string err;
    bool startedServer = false;
    for (int i = 0; i < 20 && !startedServer; ++i) {
      startedServer =
          server_->start(static_cast<std::uint16_t>(port_ + i), &err);
      if (startedServer)
        port_ = static_cast<quint16>(port_ + i);
    }
    QVERIFY2(startedServer, err.c_str());

    // 2) 桥接层 + QML 引擎
    GameBridge bridge;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("game"), &bridge);
    engine.load(QUrl(QStringLiteral("qrc:/ui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml 加载失败");
    auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(win);
    QVERIFY(QTest::qWaitForWindowExposed(win));
    win->requestActivate();
    const bool active = QTest::qWaitForWindowActive(win, 3000);
    qInfo() << "window active:" << active;
    QTest::qWait(250);
    shot(win, QStringLiteral("01_lobby_disconnected.png"));

    // 3)
    // 点右上角设置按钮：弹窗里先填非法地址应报错且不关闭，再填正确地址与名称保存
    // -> 立即连接
    auto *settingsBtn =
        win->findChild<QQuickItem *>(QStringLiteral("settingsButton"));
    auto *dlg = win->findChild<QQuickItem *>(QStringLiteral("settingsDialog"));
    auto *serverInput =
        win->findChild<QQuickItem *>(QStringLiteral("serverInput"));
    auto *nameInput = win->findChild<QQuickItem *>(QStringLiteral("nameInput"));
    QVERIFY2(settingsBtn && dlg && serverInput && nameInput,
             "找不到设置弹窗相关对象");
    const QPointF gearLocal(settingsBtn->width() / 2,
                            settingsBtn->height() / 2);
    QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier,
                      settingsBtn->mapToScene(gearLocal).toPoint());
    QTest::qWait(150);
    QVERIFY2(dlg->isVisible(), "点击设置按钮后设置弹窗应可见");
    shot(win, QStringLiteral("01b_settings_dialog.png"));

    const QString addr = QStringLiteral("127.0.0.1:") + QString::number(port_);
    serverInput->setProperty("text", QStringLiteral("bad-address"));
    nameInput->setProperty("text", QStringLiteral("alice"));
    QMetaObject::invokeMethod(dlg, "submit");
    QTest::qWait(80);
    QVERIFY2(dlg->isVisible(), "非法服务器地址时弹窗不应关闭");
    QVERIFY2(!dlg->property("errorText").toString().isEmpty(),
             "非法地址应显示错误提示");
    QVERIFY(!bridge.connected());
    shot(win, QStringLiteral("01c_settings_error.png"));

    serverInput->setProperty("text", addr);
    QMetaObject::invokeMethod(dlg, "submit");
    QTest::qWait(120);
    QVERIFY2(!dlg->isVisible(), "保存合法设置后弹窗应关闭");
    QCOMPARE(bridge.server(), addr);
    QCOMPARE(bridge.myName(), QStringLiteral("alice"));
    QVERIFY2(waitFor([&] { return bridge.connected(); }), "连接服务器超时");
    QVERIFY(waitFor([&] { return bridge.rooms().isEmpty(); }));

    // 4) 通过「创建房间」弹窗填写自定义房间名创建房间（Alice 自动成为座位 0）
    auto *createBtn =
        findByObjectName(win->contentItem(), QStringLiteral("createRoomBtn"));
    QVERIFY2(createBtn, "找不到创建房间按钮");
    QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier,
                      createBtn
                          ->mapToScene(QPointF(createBtn->width() / 2,
                                               createBtn->height() / 2))
                          .toPoint());
    QTest::qWait(150);
    auto *createDlg =
        win->findChild<QQuickItem *>(QStringLiteral("createRoomDialog"));
    auto *roomInput =
        win->findChild<QQuickItem *>(QStringLiteral("roomNameInput"));
    auto *roomPlaceholder =
        win->findChild<QQuickItem *>(QStringLiteral("roomNamePlaceholder"));
    QVERIFY2(createDlg && roomInput && roomPlaceholder,
             "找不到创建房间弹窗/房间名输入框");
    QVERIFY2(createDlg->isVisible(), "点击创建房间应弹出房间名输入框");
    QCOMPARE(bridge.defaultRoomName(), QStringLiteral("alice的房间"));
    QCOMPARE(roomPlaceholder->property("text").toString(),
             QStringLiteral("alice的房间"));
    shot(win, QStringLiteral("01d_create_room_dialog.png"));
    roomInput->setProperty("text", QStringLiteral("Alice 的测试房"));
    auto *confirmBtn = findByObjectName(win->contentItem(),
                                        QStringLiteral("createRoomConfirmBtn"));
    QVERIFY2(confirmBtn, "找不到创建房间确认按钮");
    QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier,
                      confirmBtn
                          ->mapToScene(QPointF(confirmBtn->width() / 2,
                                               confirmBtn->height() / 2))
                          .toPoint());
    QTest::qWait(100);
    QVERIFY2(!createDlg->isVisible(), "提交后创建房间弹窗应关闭");
    QVERIFY2(waitFor([&] { return bridge.inRoom(); }), "进入房间超时");
    QCOMPARE(bridge.roomRole(), 1);
    QCOMPARE(bridge.roomName(), QStringLiteral("Alice 的测试房"));
    QTest::qWait(200);
    shot(win, QStringLiteral("02_room_waiting.png"));

    // 5) Bob 加入 -> 开局
    client::GameSession bob;
    bob.connect("127.0.0.1", port_, "bob");
    QVERIFY2(waitFor([&] { return bob.is_connected(); }), "bob 连接超时");
    bob.join_room(bridge.roomId(), false);
    QVERIFY2(waitFor([&] { return bridge.started() && bob.game_started(); }),
             "开局超时");
    QVERIFY(
        waitFor([&] { return bridge.seat1Name() == QStringLiteral("bob"); }));
    QCOMPARE(pawnAt(bridge, 0), QPoint(4, 0));
    QCOMPARE(pawnAt(bridge, 1), QPoint(4, 8));
    QVERIFY(bridge.canAct());
    QTest::qWait(350);

    auto *bv = win->findChild<QQuickItem *>(QStringLiteral("boardView"));
    QVERIFY2(bv, "找不到 boardView");
    auto *ghost = bv->findChild<QQuickItem *>(QStringLiteral("previewGhost"));
    QVERIFY2(ghost, "找不到预览板子 previewGhost");
    const Geom geo(bv);
    bv->forceActiveFocus();
    QTest::qWait(60);
    qInfo() << "window active:" << win->isActive()
            << "focus is boardView:" << (win->activeFocusItem() == bv)
            << "board side:" << bv->width();
    shot(win, QStringLiteral("03_game_start.png"));

    // 6) 键盘走子：D 让 Alice (4,0)->(5,0)
    pressKey(win, bv, Qt::Key_D);
    QCOMPARE(pawnAt(bridge, 0), QPoint(5, 0));
    QVERIFY2(waitFor([&] {
               const auto s = bob.snapshot_json();
               return s.find("\"pawns\":[[5,0],[4,8]]") != std::string::npos;
             }),
             "bob 未同步 alice 的移动");

    // 7) 交替走到相邻：alice (5,0)->(5,4)，bob (4,8)->(5,5)
    auto bobMove = [&](int x, int y) {
      QVERIFY2(
          bob.move(x, y),
          qPrintable(QStringLiteral("bob 走子失败 (%1,%2)").arg(x).arg(y)));
      QVERIFY2(waitFor([&] { return pawnAt(bridge, 1) == QPoint(x, y); }),
               "alice 未同步 bob 的移动");
      QTest::qWait(30);
    };
    bobMove(5, 8);
    pressKey(win, bv, Qt::Key_S);
    QCOMPARE(pawnAt(bridge, 0), QPoint(5, 1));
    bobMove(5, 7);
    pressKey(win, bv, Qt::Key_S);
    QCOMPARE(pawnAt(bridge, 0), QPoint(5, 2));
    bobMove(5, 6);
    pressKey(win, bv, Qt::Key_S);
    QCOMPARE(pawnAt(bridge, 0), QPoint(5, 3));
    bobMove(5, 5);
    pressKey(win, bv, Qt::Key_S);
    QCOMPARE(pawnAt(bridge, 0), QPoint(5, 4));
    QVERIFY(waitFor([&] { return !bridge.canAct(); })); // 轮到 bob

    // Bob 放一面横墙 (4,5) 过渡回合（橙色墙）；它同时挡住 (5,5)→(5,6)
    // 的直跳，后面用来验证"直跳被墙挡住时才可斜跳"
    QVERIFY2(bob.place_wall(4, 5, 0), "bob 放墙失败");
    QVERIFY2(waitFor([&] { return wallsOf(bridge).size() == 1; }),
             "alice 未同步 bob 的墙");
    QVERIFY(bridge.canAct());
    {
      const QVariantList w = wallsOf(bridge).first().toList();
      QCOMPARE(w.value(0).toInt(), 4);
      QCOMPARE(w.value(1).toInt(), 5);
      QCOMPARE(w.value(2).toInt(), 0);
      QCOMPARE(w.value(3).toInt(), 1); // 座位 1 -> 橙色
    }
    QTest::qWait(250);

    // 8) 相邻对方：按 S 踩上 bob（中转），按 W 撤回，再按 S 中转；
    //    此时直跳 (5,6) 被 H(4,5) 挡住，只能斜跳：按 D 到 (6,5)
    pressKey(win, bv, Qt::Key_S);
    QCOMPARE(pawnAt(bridge, 0), QPoint(5, 4)); // 还没真正移动
    QVERIFY2(bv->property("transit").toBool(), "按 S 应进入中转状态");
    QVERIFY2(bv->property("hint").toString().contains(QStringLiteral("中转")),
             "中转提示缺失");
    QTest::qWait(250);
    shot(win, QStringLiteral("04_transit.png"));

    // 直跳被墙挡住时按 S（正后方）应被拒绝并说明原因
    pressKey(win, bv, Qt::Key_S);
    QVERIFY2(bv->property("transit").toBool(), "直跳失败后应仍停在中转状态");
    QCOMPARE(pawnAt(bridge, 0), QPoint(5, 4));
    QCOMPARE(bv->property("hintKind").toInt(), 2);

    pressKey(win, bv, Qt::Key_W);
    QVERIFY2(!bv->property("transit").toBool(), "按回原位应撤回中转");
    QCOMPARE(pawnAt(bridge, 0), QPoint(5, 4));
    QCOMPARE(bv->property("hint").toString(), QStringLiteral("已撤回，未移动"));

    pressKey(win, bv, Qt::Key_S);
    QVERIFY(bv->property("transit").toBool());
    pressKey(win, bv, Qt::Key_D); // 直跳被 H(4,5) 挡住 -> 斜落到 (6,5)
    QCOMPARE(pawnAt(bridge, 0), QPoint(6, 5));
    // 两段动画：第一段先到对方格 (5,5)，第二段再到 (6,5)
    QVERIFY2(bv->property("viaActive").toBool(), "应处于两段动画中");
    QCOMPARE(bv->property("p0x").toReal(), 5.0);
    QCOMPARE(bv->property("p0y").toReal(), 5.0);
    shot(win, QStringLiteral("05_via_mid.png"));
    QVERIFY2(waitFor([&] { return !bv->property("viaActive").toBool(); }, 2000),
             "两段动画未结束");
    QCOMPARE(bv->property("p0x").toReal(), 6.0);
    QCOMPARE(bv->property("p0y").toReal(), 5.0);
    QVERIFY2(waitFor([&] {
               return bob.snapshot_json().find("\"pawns\":[[6,5],[5,5]]") !=
                      std::string::npos;
             }),
             "bob 未同步跳跃结果");
    QVERIFY(waitFor([&] { return !bridge.canAct(); }));

    // Bob 走一步 (5,5)->(5,4)，轮到 Alice 放板子
    bobMove(5, 4);
    QVERIFY(bridge.canAct());
    QTest::qWait(200);

    // 9) 放板子：空格切换，T 切横竖，鼠标找最近十字点
    QCOMPARE(bv->property("mode").toInt(), 0);
    pressKey(win, bv, Qt::Key_Space);
    QCOMPARE(bv->property("mode").toInt(), 1);
    QCOMPARE(bv->property("wallDir").toInt(), 0); // 开局默认横向
    pressKey(win, bv, Qt::Key_T);
    QCOMPARE(bv->property("wallDir").toInt(), 1);
    pressKey(win, bv, Qt::Key_T);
    QCOMPARE(bv->property("wallDir").toInt(), 0);

    // 最近十字点 (0,0)，横向 -> 可行（绿色）
    moveTo(win, bv, geo.cross(0, 0));
    QVERIFY2(bv->property("previewActive").toBool(),
             "鼠标在棋盘内应显示板子预览");
    QCOMPARE(bv->property("previewX").toInt(), 0);
    QCOMPARE(bv->property("previewY").toInt(), 0);
    QVERIFY2(bv->property("previewOk").toBool(),
             qPrintable(bv->property("previewWhy").toString()));
    QCOMPARE(bv->property("hintKind").toInt(), 1);
    QCOMPARE(bv->property("hint").toString(), QStringLiteral("点击放置横墙"));
    shot(win, QStringLiteral("06_wall_preview_green.png"));

    // 预览板子几何：固定横条尺寸并绕十字点中心；出现后滑到 (0,0) 中心并淡入完成
    const double gcx =
        geo.pad + geo.cell + geo.gap / 2.0; // 十字点 (0,0) 中心 x/y
    QCOMPARE(qRound(ghost->width()), qRound(2 * geo.cell + geo.gap));
    QCOMPARE(qRound(ghost->height()), qRound(geo.wt));
    QVERIFY2(waitFor([&] {
               return qAbs(ghost->x() - (gcx - ghost->width() / 2.0)) < 0.6 &&
                      qAbs(ghost->y() - (gcx - ghost->height() / 2.0)) < 0.6 &&
                      qAbs(ghost->opacity() - 1.0) < 0.02;
             }),
             "预览板子未停在 (0,0) 十字点中心");
    QCOMPARE(qRound(ghost->rotation()), 0);

    // 预览转向动画：按 T 绕中心旋转 90° 变成竖向，中心和位置不变；再按 T
    // 转回横向。朝向变化必须重新校验（缓存只对同一朝向有效）。
    const int checksBeforeDir = bv->property("wallCheckCount").toInt();
    QVERIFY2(checksBeforeDir >= 1, "首次预览应调用 checkWall");
    pressKey(win, bv, Qt::Key_T);
    QCOMPARE(bv->property("wallDir").toInt(), 1);
    QCOMPARE(bv->property("wallCheckCount").toInt(), checksBeforeDir + 1);
    bool sawMidRotation = false;
    QVERIFY2(waitFor([&] {
               const qreal r = ghost->rotation();
               if (r > 1.0 && r < 89.0)
                 sawMidRotation = true; // 采样到中间角度：平滑旋转而非瞬间跳变
               return qRound(r) == 90;
             }),
             "预览板子未旋转到 90°");
    QVERIFY2(sawMidRotation, "预览板子转向应有中间帧（应为平滑动画）");
    QVERIFY2(qAbs(ghost->x() - (gcx - ghost->width() / 2.0)) < 0.6 &&
                 qAbs(ghost->y() - (gcx - ghost->height() / 2.0)) < 0.6,
             "转向时预览板子中心应保持不动");
    shot(win, QStringLiteral("06b_wall_preview_vertical.png"));
    pressKey(win, bv, Qt::Key_T);
    QCOMPARE(bv->property("wallDir").toInt(), 0);
    QCOMPARE(bv->property("wallCheckCount").toInt(), checksBeforeDir + 2);
    QVERIFY2(waitFor([&] { return qRound(ghost->rotation()) == 0; }),
             "预览板子未转回 0°");

    // 预览校验缓存：同一十字点内小幅移动复用结果，不重复调用 checkWall
    moveTo(win, bv,
           geo.cross(0, 0) + QPointF(geo.cell * 0.30, geo.cell * 0.22));
    QCOMPARE(bv->property("previewX").toInt(), 0);
    QCOMPARE(bv->property("previewY").toInt(), 0);
    QCOMPARE(bv->property("wallCheckCount").toInt(), checksBeforeDir + 2);
    QVERIFY2(bv->property("previewOk").toBool(),
             "缓存命中时预览结果应保持可行");

    // 点击放置：蓝墙出现在 (0,0,0)，归属座位 0
    QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier,
                      bv->mapToScene(geo.cross(0, 0)).toPoint());
    QTest::qWait(60);
    QVERIFY2(waitFor([&] { return wallsOf(bridge).size() == 2; }),
             "Alice 的墙未落下");
    {
      // 快照按位图顺序排列，按坐标找 Alice 的墙并检查归属颜色（座位 0 -> 蓝色）
      bool foundAliceWall = false;
      const QVariantList ws = wallsOf(bridge);
      for (const QVariant &v : ws) {
        const QVariantList w = v.toList();
        if (w.value(0).toInt() == 0 && w.value(1).toInt() == 0) {
          QCOMPARE(w.value(2).toInt(), 0);
          QCOMPARE(w.value(3).toInt(), 0);
          foundAliceWall = true;
        }
      }
      QVERIFY2(foundAliceWall, "未找到 Alice 的蓝墙 (0,0,0,0)");
    }
    QVERIFY(waitFor([&] { return !bridge.canAct(); })); // 轮到 bob
    // 落墙导致棋局版本变化：缓存失效，鼠标仍在原十字点时也会重新校验
    QVERIFY2(bv->property("wallCheckCount").toInt() > checksBeforeDir + 2,
             "棋盘变化后应让放墙预览缓存失效");
    QTest::qWait(300);
    shot(win, QStringLiteral("07_wall_placed.png"));

    // Bob 也放一面墙（橙色），再看 Alice 的预览（此时不是她的回合 ->
    // 红色不可行）
    QVERIFY2(bob.place_wall(0, 6, 1), "bob 放墙失败");
    QVERIFY2(waitFor([&] { return wallsOf(bridge).size() == 3; }),
             "alice 未同步 bob 第二面墙");
    QVERIFY(bridge.canAct());
    // 相邻的十字点 (1,0) 横向与已放下的 H(0,0) 共享格边 -> 不可行（红色）
    const int checksBeforeNewCross = bv->property("wallCheckCount").toInt();
    moveTo(win, bv, geo.cross(1, 0));
    QVERIFY(bv->property("previewActive").toBool());
    QCOMPARE(bv->property("previewX").toInt(), 1);
    QCOMPARE(bv->property("previewY").toInt(), 0);
    QVERIFY2(!bv->property("previewOk").toBool(), "重叠墙应判定不可行");
    QVERIFY(!bv->property("previewWhy").toString().isEmpty());
    QCOMPARE(bv->property("hintKind").toInt(), 2);
    QCOMPARE(bv->property("wallCheckCount").toInt(), checksBeforeNewCross + 1);
    // 新十字点内小幅移动：仍命中缓存
    moveTo(win, bv,
           geo.cross(1, 0) + QPointF(-geo.cell * 0.25, geo.cell * 0.12));
    QCOMPARE(bv->property("previewX").toInt(), 1);
    QCOMPARE(bv->property("previewY").toInt(), 0);
    QCOMPARE(bv->property("wallCheckCount").toInt(), checksBeforeNewCross + 1);
    QVERIFY2(!bv->property("previewOk").toBool(), "缓存命中时应保持不可行");
    shot(win, QStringLiteral("08_wall_preview_red.png"));

    // 鼠标移出棋盘：预览消失
    QTest::mouseMove(win, QPoint(3, 3));
    QTest::qWait(100);
    QVERIFY2(!bv->property("previewActive").toBool(),
             "鼠标离开棋盘后应隐藏板子");

    // 空格切回移动状态
    pressKey(win, bv, Qt::Key_Space);
    QCOMPARE(bv->property("mode").toInt(), 0);

    // 10) 认输 -> 对局结束
    QVERIFY2(bob.resign(), "bob 认输失败");
    QVERIFY2(waitFor([&] {
               return bridge.board().value(QStringLiteral("status")).toInt() ==
                      1;
             }),
             "alice 未收到结束状态");
    QCOMPARE(bridge.board().value(QStringLiteral("winner")).toInt(), 0);
    QVERIFY(!bridge.canAct());
    QTest::qWait(250);
    shot(win, QStringLiteral("09_finished.png"));

    // 11) 重开需双方确认：Alice 单方点「重开」不重置，Bob 也点后才重开，
    // 棋盘 / 模式 / 板子朝向全部重置
    QVERIFY2(bridge.restart(), "重开请求失败");
    QTest::qWait(300);
    QVERIFY2(bridge.board().value(QStringLiteral("status")).toInt() == 1 &&
                 wallsOf(bridge).size() == 3,
             "单方请求重开不应重置棋盘");
    QVERIFY2(bob.restart(), "bob 同意重开失败");
    QVERIFY2(waitFor([&] {
               return bridge.started() && wallsOf(bridge).isEmpty() &&
                      pawnAt(bridge, 0) == QPoint(4, 0) &&
                      pawnAt(bridge, 1) == QPoint(4, 8) &&
                      bridge.board().value(QStringLiteral("status")).toInt() ==
                          0;
             }),
             "双方确认后重开未重置");
    QCOMPARE(bv->property("mode").toInt(), 0);
    QCOMPARE(bv->property("wallDir").toInt(), 0);
    QCOMPARE(bv->property("transit").toBool(), false);
    QVERIFY(bridge.canAct()); // 覆盖先手为座位 0：重开后仍由 Alice 先走
    QTest::qWait(400);
    shot(win, QStringLiteral("10_restarted.png"));

    // 非法方向键：座位 0 在顶行 (4,0)，按 W 越界 -> 红字提示且棋子不动
    pressKey(win, bv, Qt::Key_W);
    QCOMPARE(pawnAt(bridge, 0), QPoint(4, 0));
    QCOMPARE(bv->property("hint").toString(), QStringLiteral("前方是棋盘边界"));
    QCOMPARE(bv->property("hintKind").toInt(), 2);

    // 12) 鼠标点非法格：红字提示且棋子不动
    clickAt(win, bv, geo.cellCenter(0, 0));
    QCOMPARE(pawnAt(bridge, 0), QPoint(4, 0));
    QCOMPARE(bv->property("hint").toString(), QStringLiteral("不能移动到那里"));
    QCOMPARE(bv->property("hintKind").toInt(), 2);

    // 13) 鼠标直接走子：悬停 (4,1) 高亮，点击移动
    moveTo(win, bv, geo.cellCenter(4, 1));
    QCOMPARE(bv->property("hoverCellX").toInt(), 4);
    QCOMPARE(bv->property("hoverCellY").toInt(), 1);
    QVERIFY2(bv->property("hoverOk").toBool(), "开局时 (4,1) 应是合法落点");
    QCOMPARE(bv->property("hint").toString(),
             QStringLiteral("点击格子，移动到这里"));
    shot(win, QStringLiteral("11_hover_move.png"));
    QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier,
                      bv->mapToScene(geo.cellCenter(4, 1)).toPoint());
    QTest::qWait(60);
    QCOMPARE(pawnAt(bridge, 0), QPoint(4, 1));

    // 14) 走完后轮到对方：再点格子只会提示"还没轮到你"，棋子不动
    clickAt(win, bv, geo.cellCenter(4, 2));
    QCOMPARE(pawnAt(bridge, 0), QPoint(4, 1));
    QCOMPARE(bv->property("hint").toString(), QStringLiteral("还没轮到你"));
    QCOMPARE(bv->property("hintKind").toInt(), 2);

    // 15) 离开房间回大厅；另一名用户 carol 开一个房间，验证大厅房间列表
    bridge.leaveRoom();
    QVERIFY2(waitFor([&] { return !bridge.inRoom(); }), "离开房间超时");
    client::GameSession carol;
    carol.connect("127.0.0.1", port_, "carol");
    QVERIFY2(waitFor([&] { return carol.is_connected(); }), "carol 连接超时");
    carol.create_room(std::string("carol 的测试房间"));
    QVERIFY2(waitFor([&] { return bridge.rooms().size() == 1; }),
             "大厅未收到 carol 的房间");
    QTest::qWait(300);
    shot(win, QStringLiteral("12_lobby_with_room.png"));
    const QVariantMap roomInfo = bridge.rooms().first().toMap();
    QCOMPARE(roomInfo.value(QStringLiteral("name")).toString(),
             QStringLiteral("carol 的测试房间"));
    QCOMPARE(roomInfo.value(QStringLiteral("p0")).toString(),
             QStringLiteral("carol"));
    QVERIFY(roomInfo.value(QStringLiteral("canJoin")).toBool());
    // 房间名右侧以较浅颜色显示房间编号
    auto *roomIdLabel =
        findByObjectName(win->contentItem(), QStringLiteral("roomIdLabel"));
    QVERIFY2(roomIdLabel, "找不到大厅房间编号文本");
    QCOMPARE(roomIdLabel->property("text").toString(),
             QStringLiteral("#") +
                 QString::number(roomInfo.value(QStringLiteral("id")).toInt()));

    // 16) 点大厅「观战」加入 carol 的房间：只读视图，键盘/鼠标均不能操作棋盘
    auto *watchBtn =
        findByObjectName(win->contentItem(), QStringLiteral("lobbyWatchBtn"));
    QVERIFY2(watchBtn, "找不到大厅的观战按钮");
    QTest::mouseClick(
        win, Qt::LeftButton, Qt::NoModifier,
        watchBtn
            ->mapToScene(QPointF(watchBtn->width() / 2, watchBtn->height() / 2))
            .toPoint());
    QVERIFY2(waitFor([&] { return bridge.inRoom() && bridge.roomRole() == 2; }),
             "观战加入房间失败");
    QTest::qWait(350);
    QVERIFY(!bridge.canAct());
    QCOMPARE(bv->property("interactive").toBool(), false);
    shot(win, QStringLiteral("13_observer_view.png"));
    pressKey(win, bv, Qt::Key_S);
    QTest::qWait(60);
    QCOMPARE(pawnAt(bridge, 0), QPoint(4, 0));
    // 观战者没有"重开/认输"权限：bridge 侧也直接拒绝
    QVERIFY(!bridge.restart());

    // 17) 窗口可在范围内自由缩放：最小尺寸下棋盘与侧栏仍完整，放大后正常拉伸
    QCOMPARE(win->minimumWidth(), 860);
    QCOMPARE(win->minimumHeight(), 680);
    QCOMPARE(win->maximumWidth(), 3840);
    QCOMPARE(win->maximumHeight(), 2160);
    win->resize(860, 680);
    QTest::qWait(220);
    QCOMPARE(win->width(), 860);
    QCOMPARE(win->height(), 680);
    auto *sideCol = win->findChild<QQuickItem *>(QStringLiteral("gameSide"));
    auto *bodyItem = win->findChild<QQuickItem *>(QStringLiteral("gameBody"));
    QVERIFY2(sideCol && bodyItem, "找不到对局主体/侧栏对象");
    QVERIFY2(
        sideCol->height() <= bodyItem->height() + 1,
        qPrintable(QStringLiteral("最小窗口下侧栏超出主体：侧栏 %1 > 主体 %2")
                       .arg(sideCol->height())
                       .arg(bodyItem->height())));
    QVERIFY2(bv->width() > 240 && bv->height() > 240, "最小窗口下棋盘过小");
    shot(win, QStringLiteral("15_resize_min.png"));
    win->resize(1500, 960);
    QTest::qWait(220);
    QCOMPARE(win->width(), 1500);
    QCOMPARE(win->height(), 960);
    QVERIFY2(bv->width() <= 650 && bv->height() <= 650,
             "放大窗口后棋盘应按上限放大并保持可读");
    shot(win, QStringLiteral("16_resize_large.png"));
    win->resize(1240, 820);
    QTest::qWait(150);

    // 18) 创建房间时房间名留空 -> 使用默认名称 <我的名称>的房间
    bridge.leaveRoom();
    QVERIFY2(waitFor([&] { return !bridge.inRoom(); }), "离开观战房间超时");
    QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier,
                      createBtn
                          ->mapToScene(QPointF(createBtn->width() / 2,
                                               createBtn->height() / 2))
                          .toPoint());
    QTest::qWait(150);
    QVERIFY2(createDlg->isVisible(), "再次点击创建房间应弹出输入框");
    roomInput->setProperty("text", QString());
    QMetaObject::invokeMethod(createDlg, "submit");
    QVERIFY2(waitFor([&] { return bridge.inRoom(); }), "默认名称建房超时");
    QCOMPARE(bridge.roomRole(), 1);
    QCOMPARE(bridge.roomName(), QStringLiteral("alice的房间"));
    QTest::qWait(250);
    shot(win, QStringLiteral("18_default_room.png"));
    bridge.leaveRoom();
    QVERIFY2(waitFor([&] { return !bridge.inRoom(); }), "离开默认房间超时");
  }

  void offlineTwoPlayer() {
    // 不依赖服务器：点顶栏「离线对战」->「双人同屏」，验证随机先手、
    // 同键位轮流走子、颜色/高亮随回合切换、放墙预览与归属、重开、退出离线。
    QFile::remove(iniPath_); // 避免 fullFlow 保存的服务器地址自动连接
    GameBridge bridge;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("game"), &bridge);
    engine.load(QUrl(QStringLiteral("qrc:/ui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml 加载失败");
    auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(win);
    QVERIFY(QTest::qWaitForWindowExposed(win));
    win->requestActivate();
    const bool active = QTest::qWaitForWindowActive(win, 3000);
    qInfo() << "offline window active:" << active;
    QTest::qWait(150);

    QCOMPARE(bridge.offlineKind(), 0);
    QVERIFY(!bridge.inGame());

    auto clickItem = [&](QQuickItem *item) {
      QTest::mouseClick(
          win, Qt::LeftButton, Qt::NoModifier,
          item->mapToScene(QPointF(item->width() / 2, item->height() / 2))
              .toPoint());
      QTest::qWait(80);
    };
    auto *offBtn =
        win->findChild<QQuickItem *>(QStringLiteral("offlineButton"));
    auto *menu = win->findChild<QQuickItem *>(QStringLiteral("offlineMenu"));
    QVERIFY2(offBtn && menu, "找不到离线按钮/菜单");
    clickItem(offBtn);
    QVERIFY2(menu->isVisible(), "点击离线按钮应展开菜单");
    auto *twoBtn = findByObjectName(win->contentItem(),
                                    QStringLiteral("offlineTwoPlayerBtn"));
    auto *aiBtn =
        findByObjectName(win->contentItem(), QStringLiteral("offlineAiBtn"));
    QVERIFY2(twoBtn && aiBtn && aiBtn->property("usable").toBool(),
             "双人同屏与人机对战入口应均可用");
    clickItem(twoBtn);
    QVERIFY2(!menu->isVisible(), "选择玩法后菜单应关闭");
    QCOMPARE(bridge.offlineKind(), 1);
    QVERIFY(bridge.inGame());
    QVERIFY(bridge.started());
    QCOMPARE(bridge.seat0Name(), QStringLiteral("蓝方"));
    QCOMPARE(bridge.seat1Name(), QStringLiteral("橙方"));
    QVERIFY(bridge.canAct());
    auto *bv = win->findChild<QQuickItem *>(QStringLiteral("boardView"));
    QVERIFY(bv);
    QVERIFY2(!bv->property("hint").toString().isEmpty(),
             "离线模式应显示操作提示条");

    // 随机先手：采样 40 次重开，应同时出现座位 0 与座位 1 先手
    bool saw0 = false, saw1 = false;
    for (int i = 0; i < 40; ++i) {
      const int t = bridge.board().value(QStringLiteral("turn")).toInt();
      saw0 |= (t == 0);
      saw1 |= (t == 1);
      QVERIFY(bridge.restart());
      QCOMPARE(pawnAt(bridge, 0), QPoint(4, 0));
      QCOMPARE(pawnAt(bridge, 1), QPoint(4, 8));
      QVERIFY(wallsOf(bridge).isEmpty());
      QVERIFY(bridge.canAct());
    }
    QVERIFY2(saw0 && saw1, "离线先手应随机（40 次采样未见两种先手）");

    // 同键位轮流：两方都按 D（向右），棋子与颜色/高亮随当前回合切换
    const int first = bridge.board().value(QStringLiteral("turn")).toInt();
    QCOMPARE(bridge.activeSeat(), first);
    QCOMPARE(bv->property("mySeat").toInt(), first);
    pressKey(win, bv, Qt::Key_D);
    QCOMPARE(bridge.board().value(QStringLiteral("turn")).toInt(), 1 - first);
    QCOMPARE(bridge.activeSeat(), 1 - first);
    QCOMPARE(bv->property("mySeat").toInt(), 1 - first);
    QCOMPARE(pawnAt(bridge, first), QPoint(5, first == 0 ? 0 : 8));
    QVERIFY(bridge.canAct());
    pressKey(win, bv, Qt::Key_D);
    QCOMPARE(bridge.board().value(QStringLiteral("turn")).toInt(), first);
    QCOMPARE(bridge.activeSeat(), first);
    QCOMPARE(pawnAt(bridge, 1 - first), QPoint(5, 1 - first == 0 ? 0 : 8));
    QVERIFY(bridge.canAct());

    // 放墙预览与归属：空格切放板子，鼠标移到中心十字点，绿预览后点击
    pressKey(win, bv, Qt::Key_Space);
    QCOMPARE(bv->property("mode").toInt(), 1);
    const Geom geom(bv);
    moveTo(win, bv, geom.cross(4, 4));
    QVERIFY2(bv->property("previewOk").toBool(), "离线放墙预览应可行");
    const int wallOwner = bridge.board().value(QStringLiteral("turn")).toInt();
    clickAt(win, bv, geom.cross(4, 4));
    QCOMPARE(wallsOf(bridge).size(), 1);
    QCOMPARE(wallsOf(bridge).first().toList().value(3).toInt(), wallOwner);
    QCOMPARE(bridge.board().value(QStringLiteral("turn")).toInt(),
             1 - wallOwner);
    QVERIFY(bridge.canAct());
    moveTo(win, bv, QPointF(-10, -10)); // 移出棋盘，让墙按蓝/橙归属显示
    QVERIFY2(!bv->property("previewActive").toBool(),
             "鼠标移出棋盘后预览应消失");
    shot(win, QStringLiteral("19_offline_two_player.png"));

    // 退出离线：回大厅
    auto *exitBtn =
        findByObjectName(win->contentItem(), QStringLiteral("offlineExitBtn"));
    clickItem(offBtn);
    QVERIFY(menu->isVisible());
    QVERIFY2(exitBtn && exitBtn->isVisible(), "离线菜单应显示退出入口");
    clickItem(exitBtn);
    QCOMPARE(bridge.offlineKind(), 0);
    QVERIFY(!bridge.inGame());
    QVERIFY(!bridge.started());
  }

  void offlineVsAi() {
    // 点顶栏「离线对战」->「人机对战」，验证随机先手、AI 思考状态、
    // 引擎着法落地与取消/退出线程安全。
    QFile::remove(iniPath_);
    GameBridge bridge;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("game"), &bridge);
    engine.load(QUrl(QStringLiteral("qrc:/ui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml 加载失败");
    auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(win);
    QVERIFY(QTest::qWaitForWindowExposed(win));
    win->requestActivate();
    const bool active = QTest::qWaitForWindowActive(win, 3000);
    qInfo() << "vs ai window active:" << active;
    QTest::qWait(150);

    auto clickItem = [&](QQuickItem *item) {
      QTest::mouseClick(
          win, Qt::LeftButton, Qt::NoModifier,
          item->mapToScene(QPointF(item->width() / 2, item->height() / 2))
              .toPoint());
      QTest::qWait(80);
    };
    auto *offBtn =
        win->findChild<QQuickItem *>(QStringLiteral("offlineButton"));
    auto *menu = win->findChild<QQuickItem *>(QStringLiteral("offlineMenu"));
    QVERIFY2(offBtn && menu, "找不到离线按钮/菜单");
    clickItem(offBtn);
    auto *aiBtn =
        findByObjectName(win->contentItem(), QStringLiteral("offlineAiBtn"));
    QVERIFY2(aiBtn && aiBtn->property("usable").toBool(), "人机入口应可用");
    clickItem(aiBtn);
    QCOMPARE(bridge.offlineKind(), 2);
    QVERIFY(bridge.inGame());
    QVERIFY(bridge.started());
    QCOMPARE(bridge.seat0Name() == QStringLiteral("你") &&
                 bridge.seat1Name() == QStringLiteral("电脑"),
             bridge.mySeat() == 0);
    auto *bv = win->findChild<QQuickItem *>(QStringLiteral("boardView"));
    QVERIFY(bv);

    // 随机先手：连续重开（同时覆盖取消未完成的 AI 搜索），人/电脑先手都应出现；
    // 仅电脑先手时开局才自动思考，人先手时可以直接操作。
    QCOMPARE(bridge.mySeat(), 0);
    bool sawHumanFirst = false, sawAiFirst = false;
    for (int i = 0; i < 20; ++i) {
      QVERIFY(bridge.restart());
      // 重开返回时先手与思考状态已同步确定；C++ 引擎第一步直行极快，
      // 所以必须在等待事件循环前采样，否则电脑先手的局面已经走完。
      const int t = bridge.board().value(QStringLiteral("turn")).toInt();
      if (t == bridge.mySeat()) {
        sawHumanFirst = true;
        QVERIFY2(!bridge.aiThinking(), "人先手时电脑不应自动思考");
        QVERIFY(bridge.canAct());
      } else {
        sawAiFirst = true;
        QVERIFY2(bridge.aiThinking(), "电脑先手时应自动开始思考");
        QVERIFY(!bridge.canAct());
      }
      QTest::qWait(25);
    }
    QVERIFY2(sawHumanFirst && sawAiFirst,
             "人机先手应随机（20 次采样未见人先手与电脑先手）");

    // 完整走一局中的一步：无论人先手还是电脑先手，都应回到可操作状态
    const int first = bridge.board().value(QStringLiteral("turn")).toInt();
    const int human = bridge.mySeat();
    const int ai = 1 - human;
    if (first == human) {
      pressKey(win, bv, Qt::Key_D);
      QCOMPARE(pawnAt(bridge, human), QPoint(5, human == 0 ? 0 : 8));
      QVERIFY2(bridge.aiThinking(), "人走子后电脑应开始思考");
      QVERIFY2(!bridge.canAct(), "电脑思考期间不能操作棋盘");
      QVERIFY2(bv->property("hint").toString().contains(
                   QStringLiteral("电脑思考中")),
               "电脑思考提示缺失");
    } else {
      QVERIFY2(bridge.aiThinking(), "电脑先手时应自动开始思考");
      QVERIFY(!bridge.canAct());
    }
    const QPoint aiBefore = pawnAt(bridge, ai);
    const int wallsBefore = wallsOf(bridge).size();
    QVERIFY2(waitFor([&] { return !bridge.aiThinking(); }, 15000),
             "电脑思考超时");
    QVERIFY2(
        waitFor(
            [&] {
              return bridge.board().value(QStringLiteral("turn")).toInt() ==
                     human;
            },
            2000),
        "电脑未交还回合");
    QVERIFY2(pawnAt(bridge, ai) != aiBefore ||
                 wallsOf(bridge).size() > wallsBefore,
             "电脑应走出合法着法");
    QVERIFY(bridge.canAct());
    shot(win, QStringLiteral("20_offline_vs_ai.png"));

    // 退出离线：线程已回收
    clickItem(offBtn);
    auto *exitBtn =
        findByObjectName(win->contentItem(), QStringLiteral("offlineExitBtn"));
    QVERIFY2(exitBtn && exitBtn->isVisible(), "离线菜单应显示退出入口");
    clickItem(exitBtn);
    QCOMPARE(bridge.offlineKind(), 0);
    QVERIFY(!bridge.inGame());
    QVERIFY(!bridge.aiThinking());
  }

  void serverHistoryDropdown() {
    // 服务器地址下拉：按上次使用时间倒序、去重、最新即默认；
    // 仅成功保存设置时同步缓存，启动/重连/刷新房间列表不改写缓存。
    QFile::remove(iniPath_);
    GameBridge bridge;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("game"), &bridge);
    engine.load(QUrl(QStringLiteral("qrc:/ui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml 加载失败");
    auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(win);
    QVERIFY(QTest::qWaitForWindowExposed(win));
    win->requestActivate();
    QTest::qWait(150);

    auto clickItem = [&](QQuickItem *item) {
      QTest::mouseClick(
          win, Qt::LeftButton, Qt::NoModifier,
          item->mapToScene(QPointF(item->width() / 2, item->height() / 2))
              .toPoint());
      QTest::qWait(80);
    };

    auto *settingsBtn =
        win->findChild<QQuickItem *>(QStringLiteral("settingsButton"));
    auto *dlg = win->findChild<QQuickItem *>(QStringLiteral("settingsDialog"));
    auto *serverInput =
        win->findChild<QQuickItem *>(QStringLiteral("serverInput"));
    auto *nameInput = win->findChild<QQuickItem *>(QStringLiteral("nameInput"));
    auto *arrow = findByObjectName(win->contentItem(),
                                   QStringLiteral("serverHistoryBtn"));
    auto *popup = findByObjectName(win->contentItem(),
                                   QStringLiteral("serverHistoryPopup"));
    QVERIFY2(settingsBtn && dlg && serverInput && nameInput && arrow && popup,
             "找不到设置弹窗 / 小三角 / 历史下拉列表");

    QVERIFY(bridge.serverHistory().isEmpty());
    clickItem(settingsBtn);
    QVERIFY(dlg->isVisible());
    QVERIFY(!popup->isVisible());
    clickItem(arrow);
    QVERIFY2(!popup->isVisible(), "无历史地址时不应展开下拉");

    const QString a = QStringLiteral("127.0.0.1:9001");
    const QString b = QStringLiteral("127.0.0.1:9002");
    const QString c = QStringLiteral("127.0.0.1:9003");
    auto saveAddr = [&](const QString &addr) {
      QMetaObject::invokeMethod(dlg, "open", Q_ARG(QVariant, bridge.server()),
                                Q_ARG(QVariant, QStringLiteral("alice")));
      QTest::qWait(40);
      QVERIFY(dlg->isVisible());
      serverInput->setProperty("text", addr);
      nameInput->setProperty("text", QStringLiteral("alice"));
      QMetaObject::invokeMethod(dlg, "submit");
      QTest::qWait(60);
      QVERIFY(!dlg->isVisible());
    };
    saveAddr(a);
    saveAddr(b);
    saveAddr(c);
    saveAddr(b); // 再次使用 b：置顶且去重
    QCOMPARE(bridge.server(), b);
    QCOMPARE(bridge.serverHistory(), QVariantList({b, c, a}));

    // 重连 / 刷新房间列表不写入缓存
    bridge.reconnect();
    bridge.refreshRooms();
    QTest::qWait(60);
    QCOMPARE(bridge.serverHistory(), QVariantList({b, c, a}));
    {
      GameBridge reloaded;
      QCOMPARE(reloaded.server(), b);
      QCOMPARE(reloaded.serverHistory(), QVariantList({b, c, a}));
    }

    clickItem(settingsBtn);
    QCOMPARE(serverInput->property("text").toString(), b);
    clickItem(arrow);
    QVERIFY2(popup->isVisible(), "点击小三角应展开历史列表");
    QVERIFY(dlg->property("historyOpen").toBool());
    shot(win, QStringLiteral("21_server_history.png"));

    QList<QQuickItem *> items;
    std::function<void(QQuickItem *)> collect = [&](QQuickItem *root) {
      if (!root)
        return;
      if (root->objectName() == QStringLiteral("serverHistoryItem"))
        items.append(root);
      for (QQuickItem *child : root->childItems())
        collect(child);
    };
    collect(win->contentItem());
    QCOMPARE(items.size(), 3);
    clickItem(items[1]); // 选第二项 c
    QCOMPARE(serverInput->property("text").toString(), c);
    QVERIFY(!popup->isVisible());
    clickItem(arrow);
    QVERIFY(popup->isVisible());
    QTest::qWait(450); // 避开连续双击判定
    clickItem(arrow);
    QVERIFY(!popup->isVisible());
  }

  void offlineVsAiMctsLevels() {
    // 人机难度档：默认「强」，侧栏切换并写入设置；MCTS 思考进度与着法落地。
    QFile::remove(iniPath_);
    GameBridge bridge;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("game"), &bridge);
    engine.load(QUrl(QStringLiteral("qrc:/ui/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml 加载失败");
    auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(win);
    QVERIFY(QTest::qWaitForWindowExposed(win));
    win->requestActivate();
    QTest::qWait(150);

    auto clickItem = [&](QQuickItem *item) {
      QTest::mouseClick(
          win, Qt::LeftButton, Qt::NoModifier,
          item->mapToScene(QPointF(item->width() / 2, item->height() / 2))
              .toPoint());
      QTest::qWait(80);
    };
    auto *offBtn =
        win->findChild<QQuickItem *>(QStringLiteral("offlineButton"));
    QVERIFY(offBtn);
    clickItem(offBtn);
    auto *aiBtn =
        findByObjectName(win->contentItem(), QStringLiteral("offlineAiBtn"));
    QVERIFY2(aiBtn && aiBtn->property("usable").toBool(), "人机入口应可用");
    clickItem(aiBtn);
    QCOMPARE(bridge.offlineKind(), 2);

    QCOMPARE(bridge.aiLevel(), 2);
    QCOMPARE(bridge.aiLevelName(), QStringLiteral("强"));

    auto *lv3 =
        findByObjectName(win->contentItem(), QStringLiteral("aiLevelBtn3"));
    auto *lv1 =
        findByObjectName(win->contentItem(), QStringLiteral("aiLevelBtn1"));
    QVERIFY2(lv3 && lv1 && lv3->isVisible(), "找不到难度按钮");
    clickItem(lv3);
    QCOMPARE(bridge.aiLevel(), 3);
    QCOMPARE(bridge.aiLevelName(), QStringLiteral("大师"));
    {
      GameBridge reloaded;
      QCOMPARE(reloaded.aiLevel(), 3);
    }
    clickItem(lv1); // 普通（7500 rollouts），测试更快
    QCOMPARE(bridge.aiLevel(), 1);
    auto *bv = win->findChild<QQuickItem *>(QStringLiteral("boardView"));
    QVERIFY(bv);
    shot(win, QStringLiteral("22_ai_levels.png"));

    const int human = bridge.mySeat();
    for (int i = 0;
         i < 20 &&
         bridge.board().value(QStringLiteral("turn")).toInt() != human;
         ++i) {
      QVERIFY(bridge.restart());
      QTest::qWait(25);
    }
    QCOMPARE(bridge.board().value(QStringLiteral("turn")).toInt(), human);
    QVERIFY(!bridge.aiThinking());

    pressKey(win, bv, Qt::Key_D);
    QVERIFY2(bridge.aiThinking(), "人走子后电脑应开始 MCTS 思考");
    QVERIFY2(waitFor(
                 [&] {
                   return bridge.aiProgress() > 0.0 &&
                          bridge.aiProgress() < 1.0;
                 },
                 3000),
             "未收到 MCTS 思考进度");
    QVERIFY2(
        bv->property("hint").toString().contains(QStringLiteral("电脑思考中")),
        "思考进度提示缺失");
    QVERIFY2(waitFor([&] { return !bridge.aiThinking(); }, 15000),
             "MCTS 思考超时");
    QCOMPARE(bridge.aiProgress(), 1.0);
    QCOMPARE(bridge.board().value(QStringLiteral("turn")).toInt(), human);
    QVERIFY(bridge.canAct());
  }
};

QTEST_MAIN(UiTest)
#include "test_ui.moc"
