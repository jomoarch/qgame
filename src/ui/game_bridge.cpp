#include "ui/game_bridge.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <utility>

#include "common/json.hpp"
#include "ui/ai_adapter.hpp"

namespace {

QString qstr(const std::string &s) { return QString::fromStdString(s); }

// 服务器地址历史最多保留条数（按上次使用时间倒序，去重）
constexpr int kMaxServerHistory = 20;

// 设置文件位置：默认放 exe 同目录的 qgame_settings.ini（便携）；
// 如果程序在临时目录里运行（7z 自解压单文件会解到 %TEMP%\7zS...，退出后删除），
// 或 exe 所在目录不可写，就改放
// %LOCALAPPDATA%\qgame\qgame_settings.ini，保证设置能保留。
QString resolveSettingsPath() {
  const QString appDir =
      QDir::cleanPath(QCoreApplication::applicationDirPath());
  const QString tmpDir = QDir::cleanPath(QDir::tempPath());
  const bool inTemp =
      !tmpDir.isEmpty() &&
      appDir.startsWith(tmpDir + QLatin1Char('/'), Qt::CaseInsensitive);
  if (!inTemp && QFileInfo(appDir).isWritable())
    return QDir(appDir).filePath(QStringLiteral("qgame_settings.ini"));
  const QString dataDir = QDir(QStandardPaths::writableLocation(
                                   QStandardPaths::GenericConfigLocation))
                              .filePath(QStringLiteral("qgame"));
  QDir().mkpath(dataDir);
  return QDir(dataDir).filePath(QStringLiteral("qgame_settings.ini"));
}

} // namespace

// ---------------------------------------------------------------- 生命周期

GameBridge::GameBridge(QObject *parent) : QObject(parent) {
  settingsPath_ = resolveSettingsPath();
  loadSettings();
  boardCopy_.reset();

  session_.on_connected = [this] { dispatch([this] { handleConnected(); }); };
  session_.on_disconnected = [this](const std::string &r) {
    dispatch([this, r] { handleDisconnected(r); });
  };
  session_.on_rooms = [this](const std::string &j) {
    dispatch([this, j] { handleRooms(j); });
  };
  session_.on_room = [this](const std::string &j) {
    dispatch([this, j] { handleRoom(j); });
  };
  session_.on_game_start = [this] { dispatch([this] { handleGameStart(); }); };
  session_.on_restart_wait = [this] {
    dispatch(
        [this] { emit toast(QStringLiteral("已请求重开，等待对方确认")); });
  };
  session_.on_restart_request = [this](int s) {
    dispatch([this, s] {
      const QString who =
          s == 0 ? seat0Name_ : (s == 1 ? seat1Name_ : QString());
      emit toast((who.isEmpty() ? QStringLiteral("对方") : who) +
                 QStringLiteral(" 请求重开，点击「重开」同意"));
    });
  };
  session_.on_action = [this](int s, const std::string &j) {
    dispatch([this, s, j] { handleAction(s, j); });
  };
  session_.on_snapshot = [this](const std::string &j) {
    dispatch([this, j] { handleSnapshot(j); });
  };
  session_.on_error = [this](const std::string &m) {
    dispatch([this, m] { emit toast(qstr(m)); });
  };

  refreshBoard();
  if (!server_.isEmpty())
    connectToServer();
}

GameBridge::~GameBridge() {
  stopAi();
  cEngine_.reset();
  mctsEngine_.reset();
  // 先摘掉回调再销毁会话（会话析构会 join IO 线程）
  session_.on_connected = nullptr;
  session_.on_disconnected = nullptr;
  session_.on_rooms = nullptr;
  session_.on_room = nullptr;
  session_.on_game_start = nullptr;
  session_.on_restart_wait = nullptr;
  session_.on_restart_request = nullptr;
  session_.on_action = nullptr;
  session_.on_snapshot = nullptr;
  session_.on_error = nullptr;
  session_.disconnect();
}

void GameBridge::dispatch(std::function<void()> fn) {
  if (QThread::currentThread() == thread()) {
    fn();
  } else {
    QMetaObject::invokeMethod(this, std::move(fn), Qt::QueuedConnection);
  }
}

// ---------------------------------------------------------------- 设置

void GameBridge::loadSettings() {
  QSettings st(settingsPath_, QSettings::IniFormat);
  server_ = st.value(QStringLiteral("server")).toString().trimmed();
  name_ = st.value(QStringLiteral("name")).toString().trimmed();
  aiLevel_ = st.value(QStringLiteral("aiLevel"), 2).toInt();
  if (aiLevel_ < 0 || aiLevel_ >= ai::kLevelCount)
    aiLevel_ = 2;
  loadServerHistory(st);
  // 最新使用过的地址即默认服务器；老配置文件没有历史时，把当前地址作为唯一一条
  if (!serverEntries_.empty())
    server_ = serverEntries_.front().address;
  else if (!server_.isEmpty())
    serverEntries_.push_back({server_, 0});
  rebuildServerHistory();

  bool dirtyName = false;
  if (name_.isEmpty()) {
    // 首次运行给一个默认名字，服务器地址留空由用户在设置里手动填写
    name_ = QStringLiteral("玩家") +
            QString::number(QRandomGenerator::global()->bounded(1000, 10000));
    dirtyName = true;
  }
  if (name_.size() > 12) {
    name_ = name_.left(12);
    dirtyName = true;
  }
  if (dirtyName || !st.contains(QStringLiteral("name")))
    st.setValue(QStringLiteral("name"), name_);
  if (!st.contains(QStringLiteral("server")))
    st.setValue(QStringLiteral("server"), server_);
  st.sync();
}

void GameBridge::loadServerHistory(QSettings &st) {
  serverEntries_.clear();
  const int size = st.beginReadArray(QStringLiteral("serverHistory"));
  for (int i = 0; i < size; ++i) {
    st.setArrayIndex(i);
    const QString address =
        st.value(QStringLiteral("address")).toString().trimmed();
    const qint64 lastUsed = st.value(QStringLiteral("lastUsed")).toLongLong();
    if (address.isEmpty())
      continue;
    auto it = std::find_if(
        serverEntries_.begin(), serverEntries_.end(),
        [&](const ServerEntry &e) { return e.address == address; });
    if (it != serverEntries_.end()) {
      if (lastUsed > it->lastUsed)
        it->lastUsed = lastUsed;
    } else {
      serverEntries_.push_back({address, lastUsed});
    }
  }
  st.endArray();
  std::sort(serverEntries_.begin(), serverEntries_.end(),
            [](const ServerEntry &a, const ServerEntry &b) {
              if (a.lastUsed != b.lastUsed)
                return a.lastUsed > b.lastUsed;
              return a.address < b.address;
            });
  if (static_cast<int>(serverEntries_.size()) > kMaxServerHistory)
    serverEntries_.resize(kMaxServerHistory);
}

void GameBridge::saveServerHistory(QSettings &st) {
  st.beginWriteArray(QStringLiteral("serverHistory"));
  for (int i = 0; i < static_cast<int>(serverEntries_.size()); ++i) {
    st.setArrayIndex(i);
    st.setValue(QStringLiteral("address"), serverEntries_[i].address);
    st.setValue(QStringLiteral("lastUsed"), serverEntries_[i].lastUsed);
  }
  st.endArray();
}

void GameBridge::touchServerHistory(const QString &address) {
  qint64 now = QDateTime::currentMSecsSinceEpoch();
  for (const ServerEntry &e : serverEntries_)
    now = std::max(now, e.lastUsed + 1);
  auto it =
      std::find_if(serverEntries_.begin(), serverEntries_.end(),
                   [&](const ServerEntry &e) { return e.address == address; });
  if (it != serverEntries_.end())
    it->lastUsed = now;
  else
    serverEntries_.push_back({address, now});
  std::sort(serverEntries_.begin(), serverEntries_.end(),
            [](const ServerEntry &a, const ServerEntry &b) {
              if (a.lastUsed != b.lastUsed)
                return a.lastUsed > b.lastUsed;
              return a.address < b.address;
            });
  if (static_cast<int>(serverEntries_.size()) > kMaxServerHistory)
    serverEntries_.resize(kMaxServerHistory);
  rebuildServerHistory();
  emit serverHistoryChanged();
}

void GameBridge::rebuildServerHistory() {
  serverHistory_.clear();
  for (const ServerEntry &e : serverEntries_)
    serverHistory_.append(e.address);
}

void GameBridge::saveSettings() {
  QSettings st(settingsPath_, QSettings::IniFormat);
  st.setValue(QStringLiteral("server"), server_);
  st.setValue(QStringLiteral("name"), name_);
  st.setValue(QStringLiteral("aiLevel"), aiLevel_);
  saveServerHistory(st);
  st.sync();
}

QString GameBridge::applySettings(const QString &serverRaw,
                                  const QString &nameRaw) {
  const QString server = serverRaw.trimmed();
  const QString name = nameRaw.trimmed();
  static const QRegularExpression re(
      QStringLiteral("^([A-Za-z0-9.\\-]+):(\\d{1,5})$"));
  const QRegularExpressionMatch m = re.match(server);
  if (!m.hasMatch())
    return QStringLiteral("服务器地址格式应为 IP:端口，例如 192.168.1.20:9000");
  const int port = m.captured(2).toInt();
  if (port < 1 || port > 65535)
    return QStringLiteral("端口需在 1–65535 之间");
  if (name.isEmpty())
    return QStringLiteral("名称不能为空");
  if (name.size() > 12)
    return QStringLiteral("名称最多 12 个字符");

  const bool srvChanged = server != server_;
  const bool nmChanged = name != name_;
  server_ = server;
  name_ = name;
  // 仅在成功修改/刷新设置时同步缓存：更新该地址的上次使用时间并置顶、去重
  touchServerHistory(server);
  saveSettings();
  if (nmChanged)
    emit myNameChanged();
  if (srvChanged)
    emit serverChanged();

  if (srvChanged && offlineKind_ == 0) {
    // 换了服务器：清掉旧房间/列表状态，立即重连（会话会静默取消旧连接）
    connected_ = false;
    emit connectionChanged();
    clearRoomState();
    rooms_.clear();
    emit roomsChanged();
    emit toast(QStringLiteral("已保存，正在连接 ") + server);
    connectToServer();
  } else {
    if (nmChanged && connected_ && offlineKind_ == 0)
      session_.rename(name_.toStdString());
    emit toast(nmChanged ? QStringLiteral("名称已更新")
                         : QStringLiteral("设置已保存"));
  }
  return QString();
}

void GameBridge::connectToServer() {
  const int idx = server_.lastIndexOf(QLatin1Char(':'));
  if (idx <= 0)
    return;
  bool ok = false;
  const uint port = server_.mid(idx + 1).toUInt(&ok);
  if (!ok || port == 0 || port > 65535)
    return;
  connecting_ = true;
  connected_ = false;
  emit connectionChanged();
  session_.connect(server_.left(idx).toStdString(),
                   static_cast<unsigned short>(port), name_.toStdString());
}

void GameBridge::reconnect() {
  if (server_.isEmpty()) {
    emit toast(QStringLiteral("请先在设置中填写服务器地址"));
    return;
  }
  clearRoomState();
  rooms_.clear();
  emit roomsChanged();
  emit toast(QStringLiteral("正在重新连接 ") + server_);
  connectToServer();
}

// ----------------------------------------------------------------
// 会话回调（已切到 UI 线程）

void GameBridge::handleConnected() {
  if (offlineKind_ != 0)
    return;
  connected_ = true;
  connecting_ = false;
  emit connectionChanged();
  emit toast(QStringLiteral("已连接 ") + server_);
  session_.request_rooms();
}

void GameBridge::handleDisconnected(const std::string &reason) {
  if (offlineKind_ != 0)
    return;
  connected_ = false;
  connecting_ = false;
  emit connectionChanged();
  clearRoomState();
  rooms_.clear();
  emit roomsChanged();
  const QString r = qstr(reason);
  emit toast(QStringLiteral("连接失败或已断开：") +
             (r.isEmpty() ? QStringLiteral("未知原因") : r));
}

void GameBridge::handleRooms(const std::string &text) {
  if (offlineKind_ != 0)
    return;
  json::Value v;
  if (!json::Value::parse(text, v) || !v.is_object())
    return;
  QVariantList list;
  for (const json::Value &item : v.at("rooms").items()) {
    QVariantMap m;
    m[QStringLiteral("id")] = static_cast<int>(item.at("id").as_int(0));
    m[QStringLiteral("name")] = qstr(item.at("name").as_string());
    m[QStringLiteral("playing")] = item.at("playing").as_bool(false);
    m[QStringLiteral("observers")] =
        static_cast<int>(item.at("observers").as_int(0));
    QString p0, p1;
    for (const json::Value &p : item.at("players").items()) {
      const int seat = static_cast<int>(p.at("seat").as_int(-1));
      const QString nm = qstr(p.at("name").as_string());
      if (seat == 0)
        p0 = nm;
      else if (seat == 1)
        p1 = nm;
    }
    m[QStringLiteral("p0")] = p0;
    m[QStringLiteral("p1")] = p1;
    const bool playing = m[QStringLiteral("playing")].toBool();
    m[QStringLiteral("canJoin")] = !playing && (p0.isEmpty() || p1.isEmpty());
    list.append(m);
  }
  rooms_ = list;
  emit roomsChanged();
}

void GameBridge::handleRoom(const std::string &text) {
  if (offlineKind_ != 0)
    return;
  if (text.empty()) {
    // 离开房间 / 房间被解散
    inRoom_ = false;
    roomName_.clear();
    roomRole_ = 0;
    mySeat_ = -1;
    started_ = false;
    roomPlaying_ = false;
    seat0Name_.clear();
    seat1Name_.clear();
    observers_.clear();
    lastMoveText_.clear();
    emit lastMoveChanged();
    emit roomChanged();
    refreshBoard();
    return;
  }
  json::Value v;
  if (!json::Value::parse(text, v) || !v.is_object())
    return;
  roomName_ = qstr(v.at("name").as_string());
  const bool player = v.at("role").as_string() == "player";
  roomRole_ = player ? 1 : 2;
  mySeat_ = player ? static_cast<int>(v.at("seat").as_int(-1)) : -1;
  inRoom_ = session_.room_id() != 0;
  // 观战者的 GameSession 没有 game_start
  // 阶段（直接收快照），是否开局以服务器房间状态为准
  roomPlaying_ = v.at("playing").as_bool(false);
  started_ = player ? session_.game_started() : roomPlaying_;
  seat0Name_.clear();
  seat1Name_.clear();
  for (const json::Value &p : v.at("players").items()) {
    const int seat = static_cast<int>(p.at("seat").as_int(-1));
    const QString nm = qstr(p.at("name").as_string());
    if (seat == 0)
      seat0Name_ = nm;
    else if (seat == 1)
      seat1Name_ = nm;
  }
  QVariantList obs;
  for (const json::Value &o : v.at("observers").items()) {
    obs.append(qstr(o.at("name").as_string()));
  }
  observers_ = obs;
  emit roomChanged();
  refreshBoard();
}

void GameBridge::handleGameStart() {
  if (offlineKind_ != 0)
    return;
  started_ = session_.game_started();
  roomPlaying_ = true;
  lastMoveText_.clear();
  emit lastMoveChanged();
  emit roomChanged();
  refreshBoard();
  emit gameReset();
}

void GameBridge::handleSnapshot(const std::string & /*snapshotJson*/) {
  if (offlineKind_ != 0)
    return;
  // 观战者载入了服务器转发来的快照（GameSession 已写入本地内核）。
  // 快照本身不携带"是否已开局"，观战者按房间状态里的 playing
  // 判断（房间消息先于快照到达）。
  started_ = roomPlaying_;
  lastMoveText_.clear();
  emit lastMoveChanged();
  emit roomChanged();
  refreshBoard();
  emit gameReset();
}

void GameBridge::handleAction(int seat, const std::string &actionJson) {
  if (offlineKind_ != 0)
    return;
  json::Value a;
  if (json::Value::parse(actionJson, a) && a.is_object()) {
    const std::string t = a.at("t").as_string();
    const int x = static_cast<int>(a.at("x").as_int(0));
    const int y = static_cast<int>(a.at("y").as_int(0));
    const int d = static_cast<int>(a.at("d").as_int(0));
    const QString who = seatName(seat);
    if (t == "m") {
      lastMoveText_ =
          QStringLiteral("%1 移动至 (%2, %3)").arg(who).arg(x + 1).arg(y + 1);
      emit lastMoveChanged();
    } else if (t == "w") {
      lastMoveText_ =
          QStringLiteral("%1 在 (%2, %3) 放置%4")
              .arg(who)
              .arg(x + 1)
              .arg(y + 1)
              .arg(d == 0 ? QStringLiteral("横墙") : QStringLiteral("竖墙"));
      emit lastMoveChanged();
    } else if (t == "r") {
      lastMoveText_ = QStringLiteral("%1 认输").arg(who);
      emit lastMoveChanged();
    }
  }
  started_ = session_.game_started();
  refreshBoard();
}

QString GameBridge::seatName(int seat) const {
  const QString &n = seat == 0 ? seat0Name_ : seat1Name_;
  return n.isEmpty() ? QStringLiteral("座位 %1").arg(seat) : n;
}

// ---------------------------------------------------------------- 创建房间

QString GameBridge::defaultRoomName() const {
  return name_.isEmpty() ? QStringLiteral("房间")
                         : name_ + QStringLiteral("的房间");
}

void GameBridge::clearRoomState() {
  inRoom_ = false;
  roomName_.clear();
  roomRole_ = 0;
  mySeat_ = -1;
  started_ = false;
  roomPlaying_ = false;
  seat0Name_.clear();
  seat1Name_.clear();
  observers_.clear();
  lastMoveText_.clear();
  emit lastMoveChanged();
  emit roomChanged();
  refreshBoard();
}

int GameBridge::activeSeat() const {
  return offlineKind_ == 1 ? boardCopy_.turn() : mySeat_;
}

QString GameBridge::aiLevelName() const {
  return QString::fromUtf8(ai::level_info(aiLevel_).name);
}

void GameBridge::setAiLevel(int level) {
  if (level < 0 || level >= ai::kLevelCount || level == aiLevel_)
    return;
  aiLevel_ = level;
  saveSettings();
  emit aiLevelChanged();
  emit toast(QStringLiteral("人机难度已设为 ") + aiLevelName());
}

// ---------------------------------------------------------------- 离线模式

void GameBridge::startOffline(int kind) {
  if (kind != 1 && kind != 2) {
    emit toast(QStringLiteral("未知的离线玩法"));
    return;
  }
  stopAi();
  mctsEngine_.reset(); // 新开一局 / 重开：丢弃跨步复用的搜索树
  aiProvider_ = nullptr;
  if (inRoom_)
    session_.leave_room();

  offlineKind_ = kind;
  inRoom_ = false;
  roomRole_ = 1; // 复用玩家视角：允许操作棋盘，双人模式不显示"你"标签
  roomPlaying_ = true;
  started_ = true;
  observers_.clear();

  boardCopy_.reset();
  const int first = QRandomGenerator::global()->bounded(2);
  boardCopy_.set_turn(first);
  lastMoveText_.clear();
  emit lastMoveChanged();

  if (kind == 2) {
    // 座位固定：人执蓝（座位 0），电脑执橙（座位 1）；
    // 先手与座位解耦，每局随机决定谁先走，仅电脑先手时自动触发 AI 思考。
    humanSeat_ = 0;
    aiSeat_ = 1;
    mySeat_ = humanSeat_;
    roomName_ = QStringLiteral("离线 · 人机对战");
    seat0Name_ = QStringLiteral("你");
    seat1Name_ = QStringLiteral("电脑");
    emit offlineKindChanged();
    emit roomChanged();
    refreshBoard();
    emit gameReset();
    emit toast(first == humanSeat_ ? QStringLiteral("本局你先手")
                                   : QStringLiteral("本局电脑先手"));
    if (first == aiSeat_)
      scheduleAi();
  } else {
    mySeat_ = -1; // 无固定的"我方座位"，由 activeSeat 跟随当前回合
    aiSeat_ = -1;
    humanSeat_ = -1;
    roomName_ = QStringLiteral("离线 · 双人同屏");
    seat0Name_ = QStringLiteral("蓝方");
    seat1Name_ = QStringLiteral("橙方");
    emit offlineKindChanged();
    emit roomChanged();
    refreshBoard();
    emit gameReset();
    emit toast(first == 0 ? QStringLiteral("本局蓝方先手")
                          : QStringLiteral("本局橙方先手"));
  }
}

void GameBridge::exitOffline() {
  if (offlineKind_ == 0)
    return;
  stopAi();
  mctsEngine_.reset();
  aiProvider_ = nullptr;
  aiSeat_ = -1;
  humanSeat_ = -1;
  offlineKind_ = 0;
  boardCopy_.reset();
  clearRoomState();
  emit offlineKindChanged();
}

void GameBridge::stopAi() {
  if (aiThread_.joinable()) {
    ++aiGeneration_; // 使旧搜索的回投递失效
    if (aiProvider_)
      aiProvider_->stop();
    aiThread_.join();
    if (aiProvider_)
      aiProvider_->clear_stop();
  }
  aiBusy_ = false;
}

void GameBridge::scheduleAi() {
  if (offlineKind_ != 2 || aiSeat_ < 0 ||
      boardCopy_.status() != quoridor::Status::Playing ||
      boardCopy_.turn() != aiSeat_)
    return;
  stopAi();
  if (aiLevel_ == 0) {
    // 入门档：内置 C 引擎（alpha-beta），其余档为进程内 C++ MCTS
    if (!cEngine_) {
      cEngine_ = std::make_unique<ai::EngineAi>(
          static_cast<unsigned long>(QRandomGenerator::global()->generate()));
    }
    aiProvider_ = cEngine_.get();
    mctsEngine_.reset();
  } else {
    // 同难度连续思考时保留 MctsAi 实例，让引擎复用上一棵搜索树；切换难度才重建
    if (!mctsEngine_ || mctsEngine_->level() != aiLevel_)
      mctsEngine_ = std::make_unique<ai::MctsAi>(aiLevel_);
    aiProvider_ = mctsEngine_.get();
  }
  aiBoardSnapshot_ = boardCopy_;
  const std::uint64_t gen = ++aiGeneration_;
  const int seat = aiSeat_;
  aiBusy_ = true;
  aiProgress_ = 0.0;
  emit aiThinkingChanged();
  emit aiProgressChanged();
  aiProvider_->set_progress_callback([this, gen](double p) {
    dispatch([this, gen, p]() {
      if (gen == aiGeneration_) {
        aiProgress_ = p;
        emit aiProgressChanged();
      }
    });
  });
  refreshBoard();

  aiThread_ = std::thread([this, gen, seat, snap = aiBoardSnapshot_]() {
    const ai::EngineResult res = aiProvider_->choose(snap, seat);
    dispatch([this, gen, res, seat]() {
      if (gen != aiGeneration_)
        return;
      aiBusy_ = false;
      aiProgress_ = 1.0;
      emit aiThinkingChanged();
      emit aiProgressChanged();
      if (!res.ok || offlineKind_ != 2 ||
          boardCopy_.status() != quoridor::Status::Playing ||
          boardCopy_.turn() != seat || !boardCopy_.is_legal(seat, res.action)) {
        refreshBoard();
        return;
      }
      applyAiAction(res.action);
    });
  });
}

void GameBridge::applyAiAction(const quoridor::Action &a) {
  const int seat = aiSeat_;
  if (!boardCopy_.apply(seat, a)) {
    refreshBoard();
    return;
  }
  if (a.type == quoridor::OpType::Move) {
    lastMoveText_ = QStringLiteral("%1 移动至 (%2, %3)")
                        .arg(seatName(seat))
                        .arg(a.x + 1)
                        .arg(a.y + 1);
  } else if (a.type == quoridor::OpType::Wall) {
    lastMoveText_ =
        QStringLiteral("%1 在 (%2, %3) 放置%4")
            .arg(seatName(seat))
            .arg(a.x + 1)
            .arg(a.y + 1)
            .arg(a.dir == 0 ? QStringLiteral("横墙") : QStringLiteral("竖墙"));
  }
  emit lastMoveChanged();
  refreshBoard();
}

// ---------------------------------------------------------------- 棋盘视图

void GameBridge::refreshBoard() {
  QVariantMap m;
  json::Value snap;
  bool loaded = false;
  if (offlineKind_ != 0) {
    snap = boardCopy_.snapshot();
    loaded = snap.is_object();
  } else {
    const std::string text = session_.snapshot_json();
    loaded = json::Value::parse(text, snap) && snap.is_object();
    if (loaded)
      loaded = boardCopy_.load_snapshot(snap, nullptr);
  }
  if (!loaded) {
    boardCopy_.reset();
    snap = boardCopy_.snapshot();
    loaded = true;
  }

  m[QStringLiteral("turn")] = static_cast<int>(snap.at("turn").as_int(0));
  m[QStringLiteral("status")] = static_cast<int>(snap.at("status").as_int(0));
  m[QStringLiteral("winner")] = static_cast<int>(snap.at("winner").as_int(-1));

  QVariantList pawns;
  for (int s = 0; s < 2; ++s) {
    const json::Value &p = snap.at("pawns").at(static_cast<std::size_t>(s));
    QVariantList one;
    one << static_cast<int>(p.at(std::size_t(0)).as_int(0))
        << static_cast<int>(p.at(std::size_t(1)).as_int(0));
    pawns.append(QVariant::fromValue(one));
  }
  m[QStringLiteral("pawns")] = pawns;

  QVariantList wl;
  wl << static_cast<int>(snap.at("walls_left").at(std::size_t(0)).as_int(10))
     << static_cast<int>(snap.at("walls_left").at(std::size_t(1)).as_int(10));
  m[QStringLiteral("wallsLeft")] = wl;

  QVariantList walls;
  for (const json::Value &w : snap.at("walls").items()) {
    QVariantList one;
    one << static_cast<int>(w.at(std::size_t(0)).as_int(0))
        << static_cast<int>(w.at(std::size_t(1)).as_int(0))
        << static_cast<int>(w.at(std::size_t(2)).as_int(0))
        << static_cast<int>(w.size() >= 4 ? w.at(std::size_t(3)).as_int(0) : 0);
    walls.append(QVariant::fromValue(one));
  }
  m[QStringLiteral("walls")] = walls;

  const int turn = static_cast<int>(snap.at("turn").as_int(0));
  const int status = static_cast<int>(snap.at("status").as_int(0));
  const int seat = offlineKind_ == 1   ? boardCopy_.turn()
                   : offlineKind_ == 2 ? humanSeat_
                                       : session_.seat();
  const bool act = offlineKind_ == 1 ? (started_ && status == 0 && turn == seat)
                   : offlineKind_ == 2
                       ? (started_ && status == 0 && turn == seat && !aiBusy_)
                       : (session_.role() == client::Role::Player &&
                          session_.game_started() && status == 0 &&
                          turn == seat && session_.room_id() != 0);

  QVariantList legal;
  if (act) {
    for (const quoridor::Pos &p : boardCopy_.legal_moves(seat)) {
      QVariantList one;
      one << p.x << p.y;
      legal.append(QVariant::fromValue(one));
    }
  }
  m[QStringLiteral("legal")] = legal;

  board_ = m;
  canAct_ = act;
  emit boardChanged();
}

// ---------------------------------------------------------------- 房间 /
// 对局操作

void GameBridge::refreshRooms() { session_.request_rooms(); }

void GameBridge::createRoom(const QString &roomName) {
  QString nm = roomName.trimmed();
  if (nm.isEmpty())
    nm = defaultRoomName();
  session_.create_room(nm.toStdString());
}

void GameBridge::joinRoom(int roomId, bool asObserver) {
  session_.join_room(roomId, asObserver);
}

void GameBridge::leaveRoom() { session_.leave_room(); }

bool GameBridge::movePawn(int x, int y) {
  if (offlineKind_ != 0) {
    const int seat = activeSeat();
    const bool ok = boardCopy_.apply(seat, quoridor::Action::move(x, y));
    if (ok) {
      lastMoveText_ = QStringLiteral("%1 移动至 (%2, %3)")
                          .arg(seatName(seat))
                          .arg(x + 1)
                          .arg(y + 1);
      emit lastMoveChanged();
    }
    refreshBoard();
    if (ok && offlineKind_ == 2)
      scheduleAi();
    return ok;
  }
  const bool ok = session_.move(x, y);
  if (!ok)
    refreshBoard(); // 状态可能已过期：重新同步界面
  return ok;
}

bool GameBridge::placeWall(int x, int y, int dir) {
  if (offlineKind_ != 0) {
    const int seat = activeSeat();
    const bool ok = boardCopy_.apply(seat, quoridor::Action::wall(x, y, dir));
    if (ok) {
      lastMoveText_ =
          QStringLiteral("%1 在 (%2, %3) 放置%4")
              .arg(seatName(seat))
              .arg(x + 1)
              .arg(y + 1)
              .arg(dir == 0 ? QStringLiteral("横墙") : QStringLiteral("竖墙"));
      emit lastMoveChanged();
    }
    refreshBoard();
    if (ok && offlineKind_ == 2)
      scheduleAi();
    return ok;
  }
  const bool ok = session_.place_wall(x, y, dir);
  if (!ok)
    refreshBoard();
  return ok;
}

bool GameBridge::resign() {
  if (offlineKind_ != 0) {
    const int seat = activeSeat();
    const bool ok = boardCopy_.apply(seat, quoridor::Action::resign());
    if (ok) {
      lastMoveText_ = QStringLiteral("%1 认输").arg(seatName(seat));
      emit lastMoveChanged();
    }
    refreshBoard();
    return ok;
  }
  const bool ok = session_.resign();
  if (!ok)
    refreshBoard();
  return ok;
}

bool GameBridge::restart() {
  if (offlineKind_ != 0) {
    startOffline(offlineKind_);
    return true;
  }
  return session_.restart();
}

QVariantMap GameBridge::checkWall(int x, int y, int dir) {
  QVariantMap m;
  auto fail = [&](const QString &why) {
    m[QStringLiteral("ok")] = false;
    m[QStringLiteral("why")] = why;
    return m;
  };
  if (offlineKind_ != 0) {
    const int seat = activeSeat();
    if (!started_)
      return fail(QStringLiteral("对局尚未开始"));
    if (boardCopy_.status() != quoridor::Status::Playing)
      return fail(QStringLiteral("对局已结束"));
    if (boardCopy_.turn() != seat)
      return fail(QStringLiteral("还没轮到你"));
    std::string why;
    const bool ok = boardCopy_.can_place_wall(seat, x, y, dir, &why);
    m[QStringLiteral("ok")] = ok;
    m[QStringLiteral("why")] = ok ? QString() : qstr(why);
    return m;
  }
  if (session_.role() != client::Role::Player)
    return fail(QStringLiteral("观战者不能放置板子"));
  if (!session_.game_started())
    return fail(QStringLiteral("对局尚未开始"));
  if (boardCopy_.status() != quoridor::Status::Playing)
    return fail(QStringLiteral("对局已结束"));
  if (boardCopy_.turn() != session_.seat())
    return fail(QStringLiteral("还没轮到你"));
  std::string why;
  const bool ok = boardCopy_.can_place_wall(session_.seat(), x, y, dir, &why);
  m[QStringLiteral("ok")] = ok;
  m[QStringLiteral("why")] = ok ? QString() : qstr(why);
  return m;
}

void GameBridge::notifyToast(const QString &text) { emit toast(text); }
