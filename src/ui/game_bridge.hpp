#pragma once
// Qt 桥接层：把 client::GameSession 的状态与事件转成 QML 可绑定的属性 /
// 可调用方法。
//
// 设计要点：
//   * 会话回调可能来自网络 IO 线程，也可能来自调用线程（本地操作同步回调）；
//     所有回调统一经 dispatch 投递到桥接对象所在线程（UI
//     线程）后才修改状态、发信号。
//   * 设置（服务器地址 + 自己的名称）保存在 exe 同目录 qgame_settings.ini；
//     改名称立即生效（已连接时发
//     rename，不重连），改服务器地址立即重连并刷新房间列表。
//     服务器地址历史按上次使用时间倒序缓存（去重，最新即默认地址），
//     仅在成功保存/刷新设置时更新，启动连接或重连不写入。
//   * board
//   属性是给界面用的只读视图：快照字段（turn/status/winner/pawns/wallsLeft/walls）
//     + 当前操作座位全部合法移动落点 legal（仅在 canAct 时非空）+ 每个墙的归属
//     owner（分色显示）。 规则判定仍全部走 C++
//     内核：界面放墙前的绿/红预览也调用 checkWall（内核 can_place_wall）。
//   * 离线双人模式（offlineKind == 1）：本地 boardCopy_ 同时充当规则与状态源，
//     不依赖 GameSession / 服务器；随机先手，activeSeat 始终跟随
//     boardCopy_.turn()，
//     界面颜色与键位因此随当前行棋方自然切换。离线期间忽略网络回调。
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

class QSettings;

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "client/game_session.hpp"
#include "game/quoridor.hpp"
#include "ui/ai_adapter.hpp"

class GameBridge : public QObject {
  Q_OBJECT
  Q_PROPERTY(QString myName READ myName NOTIFY myNameChanged)
  Q_PROPERTY(QString server READ server NOTIFY serverChanged)
  Q_PROPERTY(QVariantList serverHistory READ serverHistory NOTIFY
                 serverHistoryChanged) // 最近使用的服务器地址（最新在前，去重）
  Q_PROPERTY(bool hasServer READ hasServer NOTIFY serverChanged)
  Q_PROPERTY(bool connected READ connected NOTIFY connectionChanged)
  Q_PROPERTY(bool connecting READ connecting NOTIFY connectionChanged)
  Q_PROPERTY(QVariantList rooms READ rooms NOTIFY roomsChanged)
  Q_PROPERTY(bool inRoom READ inRoom NOTIFY roomChanged)
  Q_PROPERTY(int roomId READ roomId NOTIFY roomChanged)
  Q_PROPERTY(QString roomName READ roomName NOTIFY roomChanged)
  Q_PROPERTY(
      int roomRole READ roomRole NOTIFY roomChanged) // 0 无 / 1 玩家 / 2 观战
  Q_PROPERTY(int mySeat READ mySeat NOTIFY roomChanged) // 玩家座位 0/1，否则 -1
  Q_PROPERTY(int offlineKind READ offlineKind NOTIFY
                 offlineKindChanged) // 0 在线 / 1 离线双人 / 2 离线人机
  Q_PROPERTY(bool inGame READ inGame NOTIFY roomChanged)
  Q_PROPERTY(
      int activeSeat READ activeSeat NOTIFY boardChanged) // 当前可操作座位
  Q_PROPERTY(bool aiThinking READ aiThinking NOTIFY aiThinkingChanged)
  Q_PROPERTY(int aiLevel READ aiLevel NOTIFY
                 aiLevelChanged) // 0 入门 / 1 普通 / 2 强 / 3 大师
  Q_PROPERTY(QString aiLevelName READ aiLevelName NOTIFY aiLevelChanged)
  Q_PROPERTY(double aiProgress READ aiProgress NOTIFY aiProgressChanged)
  Q_PROPERTY(bool aiMctsAvailable READ aiMctsAvailable CONSTANT)
  Q_PROPERTY(bool started READ started NOTIFY roomChanged)
  Q_PROPERTY(QString seat0Name READ seat0Name NOTIFY roomChanged)
  Q_PROPERTY(QString seat1Name READ seat1Name NOTIFY roomChanged)
  Q_PROPERTY(QVariantList observers READ observers NOTIFY roomChanged)
  Q_PROPERTY(QVariantMap board READ board NOTIFY boardChanged)
  Q_PROPERTY(bool canAct READ canAct NOTIFY boardChanged)
  Q_PROPERTY(QString lastMoveText READ lastMoveText NOTIFY lastMoveChanged)
  // 创建房间留空时使用的默认名称：<我的名称>的房间
  Q_PROPERTY(QString defaultRoomName READ defaultRoomName NOTIFY myNameChanged)
  Q_PROPERTY(QString settingsPath READ settingsPath CONSTANT)

public:
  explicit GameBridge(QObject *parent = nullptr);
  ~GameBridge() override;

  QString myName() const { return name_; }
  QString server() const { return server_; }
  QVariantList serverHistory() const { return serverHistory_; }
  bool hasServer() const { return !server_.isEmpty(); }
  bool connected() const { return connected_; }
  bool connecting() const { return connecting_; }
  QVariantList rooms() const { return rooms_; }
  bool inRoom() const { return inRoom_; }
  int roomId() const { return session_.room_id(); }
  QString roomName() const { return roomName_; }
  int roomRole() const { return roomRole_; }
  int mySeat() const { return mySeat_; }
  int offlineKind() const { return offlineKind_; }
  bool inGame() const { return inRoom_ || offlineKind_ != 0; }
  int activeSeat() const;
  bool aiThinking() const { return aiBusy_; }
  int aiLevel() const { return aiLevel_; }
  QString aiLevelName() const;
  double aiProgress() const { return aiProgress_; }
  bool aiMctsAvailable() const { return ai::MctsAi::available(); }
  bool started() const { return started_; }
  QString seat0Name() const { return seat0Name_; }
  QString seat1Name() const { return seat1Name_; }
  QVariantList observers() const { return observers_; }
  QVariantMap board() const { return board_; }
  bool canAct() const { return canAct_; }
  QString lastMoveText() const { return lastMoveText_; }
  QString defaultRoomName() const;
  QString settingsPath() const { return settingsPath_; }

  // 保存设置：返回空串表示成功，否则是给用户看的错误提示。
  // 名称变了：立即更新并通知服务器（已连接时 rename，不重连）；
  // 服务器地址变了：静默断开旧连接，立即重连并刷新房间列表。
  Q_INVOKABLE QString applySettings(const QString &server, const QString &name);
  Q_INVOKABLE void reconnect();
  Q_INVOKABLE void refreshRooms();
  // 创建房间：roomName 留空时使用 defaultRoomName
  Q_INVOKABLE void createRoom(const QString &roomName = QString());
  Q_INVOKABLE void joinRoom(int roomId, bool asObserver);
  Q_INVOKABLE void leaveRoom();
  // 离线模式：kind 1 = 本地双人，kind 2 = 人机（均随机先手）
  Q_INVOKABLE void startOffline(int kind);
  Q_INVOKABLE void exitOffline();
  Q_INVOKABLE void setAiLevel(int level);

  // 本地操作（仅当自己是玩家、对局已开始、轮到自己且合法时才生效）
  Q_INVOKABLE bool movePawn(int x, int y);
  Q_INVOKABLE bool placeWall(int x, int y, int dir);
  Q_INVOKABLE bool resign();
  Q_INVOKABLE bool restart();

  // 给界面做放墙预览：只用内核校验，不修改状态（也不要求轮到自己时才调用；失败带原因）。
  // 返回 {"ok": bool, "why": 失败原因}
  Q_INVOKABLE QVariantMap checkWall(int x, int y, int dir);
  // 让 QML 侧也能发统一提示条
  Q_INVOKABLE void notifyToast(const QString &text);

signals:
  void myNameChanged();
  void serverChanged();
  void serverHistoryChanged();
  void offlineKindChanged();
  void aiThinkingChanged();
  void aiLevelChanged();
  void aiProgressChanged();
  void connectionChanged();
  void roomsChanged();
  void roomChanged();
  void boardChanged();
  void lastMoveChanged();
  void toast(const QString &text);
  // 新对局 / 重开 /
  // 观战快照载入：界面应当重置本地交互状态（模式、板子方向、中转状态等）
  void gameReset();

private:
  void dispatch(std::function<void()> fn);

  void loadSettings();
  void saveSettings();
  void loadServerHistory(QSettings &st);
  void saveServerHistory(QSettings &st);
  void touchServerHistory(const QString &address);
  void rebuildServerHistory();
  void connectToServer();

  void handleConnected();
  void handleDisconnected(const std::string &reason);
  void handleRooms(const std::string &text);
  void handleRoom(const std::string &text);
  void handleGameStart();
  void handleAction(int seat, const std::string &actionJson);
  void handleSnapshot(const std::string &snapshotJson);
  void clearRoomState();
  void refreshBoard();
  QString seatName(int seat) const;
  void stopAi();     // 中止并回收当前 AI 搜索线程（UI 线程调用）
  void scheduleAi(); // 为 aiSeat_ 发起一次异步搜索
  void applyAiAction(const quoridor::Action &a);

  client::GameSession session_;
  quoridor::Game boardCopy_; // 同步会话快照的本地副本：算合法落点 / 墙预判

  std::unique_ptr<ai::EngineAi> cEngine_;
  std::unique_ptr<ai::MctsAi> mctsEngine_;
  ai::AiProvider *aiProvider_ = nullptr;
  std::thread aiThread_;
  quoridor::Game aiBoardSnapshot_;
  std::uint64_t aiGeneration_ = 0;
  int aiSeat_ = -1;
  int humanSeat_ = -1;
  bool aiBusy_ = false;
  int aiLevel_ = 2; // 默认「强」（20k rollouts）
  double aiProgress_ = 0.0;
  bool aiFallbackWarned_ = false;

  struct ServerEntry {
    QString address;
    qint64 lastUsed = 0;
  };
  QString settingsPath_;
  QString server_;
  QString name_;
  std::vector<ServerEntry> serverEntries_;
  QVariantList serverHistory_;
  bool connected_ = false;
  bool connecting_ = false;
  QVariantList rooms_;

  bool inRoom_ = false;
  int offlineKind_ = 0;
  QString roomName_;
  int roomRole_ = 0;
  int mySeat_ = -1;
  bool started_ = false;
  bool roomPlaying_ =
      false; // 服务器房间状态里的 playing（观战者据此判断是否开局）
  QString seat0Name_;
  QString seat1Name_;
  QVariantList observers_;
  QString lastMoveText_;

  QVariantMap board_;
  bool canAct_ = false;
};
