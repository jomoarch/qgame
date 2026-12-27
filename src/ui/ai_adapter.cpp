#include "ui/ai_adapter.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

#include "common/json.hpp"

namespace ai {

const LevelInfo &level_info(int level) {
  static const LevelInfo kLevels[kLevelCount] = {
      {"入门", 2500, 0.2},
      {"普通", 7500, 0.2},
      {"强", 20000, 0.2},
      {"大师", 60000, 0.2},
  };
  if (level < 0 || level >= kLevelCount)
    level = static_cast<int>(Level::Strong);
  return kLevels[level];
}

bool to_engine(const quoridor::Game &g, int seat, qr_game &out) {
  if (seat != 0 && seat != 1)
    return false;
  qr_game_init(&out);
  for (int s = 0; s < QR_NUM_PLAYERS; ++s) {
    const quoridor::Pos p = g.pawn(s);
    out.pawn[s].col = p.x;
    out.pawn[s].row = p.y;
    out.walls_left[s] = g.walls_left(s);
  }
  for (int x = 0; x < QR_WALL_GRID; ++x) {
    for (int y = 0; y < QR_WALL_GRID; ++y) {
      if (g.has_wall(x, y, 0))
        out.walls[x][y] = QR_WALL_H;
      else if (g.has_wall(x, y, 1))
        out.walls[x][y] = QR_WALL_V;
    }
  }
  out.to_move = seat;
  qr_game_sync(&out);
  return true;
}

quoridor::Action to_action(const qr_move &m) {
  if (m.type == QR_MOVE_PAWN)
    return quoridor::Action::move(m.pos.col, m.pos.row);
  return quoridor::Action::wall(m.pos.col, m.pos.row,
                                m.orient == QR_WALL_H ? 0 : 1);
}

EngineAi::EngineAi(unsigned long seed) : ai_(std::make_unique<qr_ai>()) {
  qr_ai_init(ai_.get(), seed);
  ai_->time_ms = 800;
  ai_->threads = 1;
}

EngineAi::~EngineAi() = default;

EngineResult EngineAi::choose(const quoridor::Game &g, int seat) {
  EngineResult res;
  qr_game eg;
  if (!to_engine(g, seat, eg))
    return res;
  qr_move m;
  if (qr_ai_choose_move(ai_.get(), &eg, &m) != 0)
    return res;
  const quoridor::Action a = to_action(m);
  if (!g.is_legal(seat, a))
    return res;
  res.ok = true;
  res.action = a;
  return res;
}

void EngineAi::stop() { qr_ai_stop(ai_.get()); }
void EngineAi::clear_stop() { qr_ai_clear_stop(ai_.get()); }
void EngineAi::set_time_ms(long ms) { ai_->time_ms = ms; }
void EngineAi::set_threads(int n) { ai_->threads = n; }

bool MctsAi::resolve_runtime(QString &nodeProgram, QString &scriptPath) {
  const QString appDir = QCoreApplication::applicationDirPath();
  const QStringList scripts = {
      QDir(appDir).filePath(QStringLiteral("ai/ai_cli.js")),
      QDir(appDir).filePath(
          QStringLiteral("../third_party/quoridor-ai/ai_cli.js")),
  };
  for (const QString &s : scripts) {
    if (QFileInfo::exists(s)) {
      scriptPath = s;
      break;
    }
  }
  if (scriptPath.isEmpty())
    return false;
  const QString bundled = QDir(appDir).filePath(QStringLiteral("ai/node.exe"));
  if (QFileInfo::exists(bundled)) {
    nodeProgram = bundled;
    return true;
  }
  nodeProgram = QStandardPaths::findExecutable(QStringLiteral("node"));
  return !nodeProgram.isEmpty();
}

bool MctsAi::available() {
  QString node, script;
  return resolve_runtime(node, script);
}

MctsAi::MctsAi(int level) {
  const LevelInfo &info = level_info(level);
  rollouts_ = info.rollouts;
  uctConst_ = info.uctConst;
}

EngineResult MctsAi::choose(const quoridor::Game &g, int seat) {
  EngineResult res;
  QString node, script;
  if (!resolve_runtime(node, script))
    return res;

  const int ply = g.ply();
  const int firstSeat = (g.turn() - (ply % 2) + 2) % 2;
  json::Value cmd = json::Value::object();
  cmd["cmd"] = "choose";
  cmd["rollouts"] = rollouts_;
  cmd["uctConst"] = uctConst_;
  cmd["firstSeat"] = firstSeat;
  cmd["seat"] = seat;
  json::Value hist = json::Value::array();
  for (const quoridor::Action &a : g.history())
    hist.push(a.to_json());
  cmd["history"] = std::move(hist);

  if (progressCb_)
    progressCb_(0.0);
  QProcess proc;
  proc.setProcessChannelMode(QProcess::SeparateChannels);
  proc.start(node, QStringList{script});
  if (!proc.waitForStarted(5000))
    return res;
  proc.write(QByteArray::fromStdString(cmd.dump() + "\n"));
  proc.closeWriteChannel();

  QByteArray buffer;
  const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + 90000;
  bool done = false;
  while (QDateTime::currentMSecsSinceEpoch() < deadline) {
    if (stopFlag_.load()) {
      proc.write(QByteArray("{\"cmd\":\"stop\"}\n"));
      proc.waitForBytesWritten(200);
      if (!proc.waitForFinished(200)) {
        proc.kill();
        proc.waitForFinished(1000);
      }
      return res;
    }
    if (!proc.waitForReadyRead(100)) {
      if (proc.state() == QProcess::NotRunning)
        break;
      continue;
    }
    buffer.append(proc.readAllStandardOutput());
    int idx = -1;
    while ((idx = buffer.indexOf('\n')) >= 0) {
      const std::string line(buffer.left(idx).constData(),
                             static_cast<std::size_t>(idx));
      buffer.remove(0, idx + 1);
      if (line.empty())
        continue;
      json::Value v;
      if (!json::Value::parse(line, v))
        continue;
      const std::string type = v.at("type").as_string();
      if (type == "progress") {
        if (progressCb_)
          progressCb_(v.at("value").as_double(0.0));
      } else if (type == "result") {
        done = true;
        if (v.at("ok").as_bool(false)) {
          const json::Value &m = v.at("move");
          // [[row,col],null,null] / [null,[row,col],null] /
          // [null,null,[row,col]]
          if (m.at(0).is_array()) {
            const int x = static_cast<int>(m.at(0).at(1).as_int(0));
            const int y = static_cast<int>(m.at(0).at(0).as_int(0));
            res.action = quoridor::Action::move(x, y);
          } else if (m.at(1).is_array()) {
            const int x = static_cast<int>(m.at(1).at(1).as_int(0));
            const int y = static_cast<int>(m.at(1).at(0).as_int(0));
            res.action = quoridor::Action::wall(x, y, 0);
          } else if (m.at(2).is_array()) {
            const int x = static_cast<int>(m.at(2).at(1).as_int(0));
            const int y = static_cast<int>(m.at(2).at(0).as_int(0));
            res.action = quoridor::Action::wall(x, y, 1);
          } else {
            done = false;
          }
          if (done) {
            res.elapsedMs = static_cast<long>(v.at("ms").as_int(0));
            res.winRatePct =
                static_cast<int>(v.at("winRate").as_double(0.0) * 100);
            res.ok = g.is_legal(seat, res.action);
          }
        }
      }
    }
    if (done)
      break;
  }
  if (proc.state() != QProcess::NotRunning) {
    proc.kill();
    proc.waitForFinished(1000);
  }
  if (progressCb_)
    progressCb_(1.0);
  return res;
}

} // namespace ai
