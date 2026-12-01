#include "sr/server/EventStore.h"

#include <algorithm>

#include "sr/game/WinterEvent.h"

namespace sr::server {

namespace {

constexpr const char* kColumns = "event, charid, charname, level, server, region, posx, posy, posz, registered, mode, kind, groupid";

EventEntryRow RowOf(const QueryResult& r, int i) {
    EventEntryRow e;
    e.event = EventKind(r.Int(i, 0));
    e.character = r.Int(i, 1);
    e.name = r.Text(i, 2);
    e.level = int(r.Int(i, 3));
    e.server = std::uint16_t(r.Int(i, 4));
    e.region = std::uint16_t(r.Int(i, 5));
    e.x = float(r.Double(i, 6));
    e.y = float(r.Double(i, 7));
    e.z = float(r.Double(i, 8));
    e.registered = r.Int(i, 9);
    e.mode = std::int32_t(r.Int(i, 10));
    e.kind = std::int32_t(r.Int(i, 11));
    e.group = r.Int(i, 12);
    return e;
}

bool Load(Database& db, EventKind event, std::vector<EventEntryRow>& out, std::string& error) {
    const QueryResult r = db.Query(std::string("SELECT ") + kColumns + " FROM sr_event_entries WHERE event = $1 ORDER BY registered", {int(event)});
    if (!r.Ok()) {
        error = r.Error();
        return false;
    }
    for (int i = 0; i < r.Rows(); ++i) out.push_back(RowOf(r, i));
    return true;
}

} // namespace

bool SaveEventEntry(Database& db, const EventEntryRow& e, std::string& error) {
    const QueryResult r = db.Query(std::string("INSERT INTO sr_event_entries (") + kColumns +
                                       ") VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13) "
                                       "ON CONFLICT (event, charid) DO UPDATE SET charname = EXCLUDED.charname, level = EXCLUDED.level, "
                                       "server = EXCLUDED.server, region = EXCLUDED.region, posx = EXCLUDED.posx, posy = EXCLUDED.posy, "
                                       "posz = EXCLUDED.posz, registered = EXCLUDED.registered, mode = EXCLUDED.mode, kind = EXCLUDED.kind, "
                                       "groupid = EXCLUDED.groupid",
                                   {int(e.event), e.character, e.name, e.level, int(e.server), int(std::int16_t(e.region)), double(e.x), double(e.y),
                                    double(e.z), e.registered, e.mode, e.kind, e.group});
    if (!r.Ok()) error = r.Error();
    return r.Ok();
}

bool DeleteEventEntry(Database& db, EventKind event, std::int64_t character, std::string& error) {
    const QueryResult r = db.Query("DELETE FROM sr_event_entries WHERE event = $1 AND charid = $2", {int(event), character});
    if (!r.Ok()) error = r.Error();
    return r.Ok();
}

bool LoadEventEntries(Database& db, EventKind event, std::vector<EventEntryRow>& out, std::string& error) { return Load(db, event, out, error); }

bool TakeEventEntries(Database& db, EventKind event, std::vector<EventEntryRow>& out, std::string& error) {
    return db.Transaction(
        [&](Database& tx) {
            std::vector<EventEntryRow> rows;
            if (!Load(tx, event, rows, error)) return false;
            const QueryResult d = tx.Query("DELETE FROM sr_event_entries WHERE event = $1", {int(event)});
            if (!d.Ok()) {
                error = d.Error();
                return false;
            }
            out = std::move(rows);
            return true;
        },
        error);
}

bool AddFlagEventParticipant(Database& db, std::int64_t jid, std::string& error) {
    return db.Transaction(
        [&](Database& tx) {
            const QueryResult u = tx.Query("UPDATE _flagworld_eventparticipants SET count = count + 1, latestattempt = now() WHERE jid = $1", {jid});
            if (!u.Ok()) {
                error = u.Error();
                return false;
            }
            if (u.Affected() > 0) return true;
            const QueryResult i = tx.Query("INSERT INTO _flagworld_eventparticipants (jid, latestattempt, count) VALUES ($1, now(), 1)", {jid});
            if (!i.Ok()) error = i.Error();
            return i.Ok();
        },
        error);
}

int FlagEventParticipantCount(Database& db, std::int64_t jid) {
    const QueryResult r = db.Query("SELECT coalesce(sum(count), 0) FROM _flagworld_eventparticipants WHERE jid = $1", {jid});
    return r.Ok() && r.Rows() == 1 ? int(r.Int(0, 0)) : 0;
}

bool LoadWorldEvents(Database& db, std::vector<std::string>& active, std::string& error) {
    active.clear();
    const QueryResult r = db.Query("SELECT name FROM sr_world_events WHERE active ORDER BY name");
    if (!r.Ok()) {
        error = r.Error();
        return false;
    }
    for (int i = 0; i < r.Rows(); ++i) active.push_back(r.Text(i, 0));
    return true;
}

bool SetWorldEvent(Database& db, const std::string& name, bool active, const std::string& by, std::string& error) {
    const QueryResult r = db.Query("INSERT INTO sr_world_events (name, active, changed, changedby) VALUES ($1, $2 <> 0, localtimestamp, $3) "
                                   "ON CONFLICT (name) DO UPDATE SET active = EXCLUDED.active, changed = EXCLUDED.changed, "
                                   "changedby = EXCLUDED.changedby",
                                   {name, active ? 1 : 0, by.substr(0, 64)});
    if (!r.Ok()) error = r.Error();
    return r.Ok();
}

bool LoadServerEventRefs(Database& db, std::vector<ServerEventRef>& out, std::string& error) {
    out.clear();
    const QueryResult r = db.Query(
        "SELECT id, detectingtargettype, detectingtargetid, notificationtypedetectingtarget, achievementconditiontype, "
        "achievementconditionlevel, achievementcondition, rewardtarget, giverewarddelaytime, activateclientui FROM _refserverevent "
        "WHERE service = 1 ORDER BY id");
    if (!r.Ok()) {
        error = r.Error();
        return false;
    }
    for (int i = 0; i < r.Rows(); ++i) {
        ServerEventRef e;
        e.id = std::uint32_t(r.Int(i, 0));
        e.detectingType = int(r.Int(i, 1));
        e.detectingTarget = std::uint32_t(r.Int(i, 2));
        e.notification = int(r.Int(i, 3));
        e.conditionType = int(r.Int(i, 4));
        e.conditionLevel = int(r.Int(i, 5));
        e.condition = int(r.Int(i, 6));
        e.rewardTarget = int(r.Int(i, 7));
        e.delaySeconds = int(r.Int(i, 8));
        e.gauge = r.Int(i, 9) != 0;
        out.push_back(e);
    }
    const QueryResult w = db.Query(
        "SELECT w.ownerservereventid, w.rewardid, w.refrewardid, w.rewardclass, w.masterreward, coalesce(x.applytime, 0), "
        "coalesce(x.applyexpratio, 0), coalesce(x.applysexpratio, 0), coalesce(s.regionid, 0), coalesce(s.posx, 0), coalesce(s.posy, 0), "
        "coalesce(s.posz, 0) FROM _refservereventreward w "
        "LEFT JOIN _refservereventreward_expupforplayers x ON x.ownerrewardid = w.rewardid "
        "LEFT JOIN _refservereventreward_spawnmonster s ON s.ownerrewardid = w.rewardid WHERE w.service = 1 ORDER BY w.rewardid");
    if (!w.Ok()) {
        error = w.Error();
        return false;
    }
    for (int i = 0; i < w.Rows(); ++i) {
        const std::uint32_t owner = std::uint32_t(w.Int(i, 0));
        auto it = std::find_if(out.begin(), out.end(), [&](const ServerEventRef& e) { return e.id == owner; });
        if (it == out.end()) continue;
        ServerEventRef::Reward reward;
        reward.rewardId = std::uint32_t(w.Int(i, 1));
        reward.refId = std::uint32_t(w.Int(i, 2));
        reward.rewardClass = int(w.Int(i, 3));
        reward.master = w.Int(i, 4) != 0;
        reward.applySeconds = int(w.Int(i, 5));
        reward.expRatio = int(w.Int(i, 6));
        reward.spRatio = int(w.Int(i, 7));
        reward.region = std::uint16_t(std::int16_t(w.Int(i, 8)));
        reward.x = float(w.Double(i, 9));
        reward.y = float(w.Double(i, 10));
        reward.z = float(w.Double(i, 11));
        it->rewards.push_back(reward);
    }
    return true;
}

bool LoadServerEvents(Database& db, std::vector<ServerEventRow>& out, std::string& error) {
    out.clear();
    const QueryResult r = db.Query("SELECT id, completionvalue, achievementcondition, progresscount FROM _serverevent ORDER BY id");
    if (!r.Ok()) {
        error = r.Error();
        return false;
    }
    for (int i = 0; i < r.Rows(); ++i) {
        out.push_back({std::uint32_t(r.Int(i, 0)), std::uint32_t(r.Int(i, 1)), std::uint32_t(r.Int(i, 2)), std::uint32_t(r.Int(i, 3))});
    }
    return true;
}

bool SaveServerEvent(Database& db, const ServerEventRow& row, std::string& error) {
    const QueryResult r = db.Query("INSERT INTO _serverevent (id, completionvalue, achievementcondition, progresscount) VALUES ($1, $2, $3, $4) "
                                   "ON CONFLICT (id) DO UPDATE SET completionvalue = EXCLUDED.completionvalue, "
                                   "achievementcondition = EXCLUDED.achievementcondition, progresscount = EXCLUDED.progresscount",
                                   {std::int64_t(row.id), std::int64_t(row.completions), std::int64_t(row.goal), std::int64_t(row.progress)});
    if (!r.Ok()) error = r.Error();
    return r.Ok();
}

bool AddServerEventProgress(Database& db, const ServerEventRef& ref, std::uint32_t amount, int online, ServerEventRow& after,
                            std::uint32_t& completed, std::string& error) {
    completed = 0;
    return db.Transaction(
        [&](Database& t) {
            const QueryResult r = t.Query("SELECT completionvalue, achievementcondition, progresscount FROM _serverevent WHERE id = $1 FOR UPDATE",
                                          {std::int64_t(ref.id)});
            if (!r.Ok()) return false;
            after.id = ref.id;
            if (r.Rows() == 1) {
                after.completions = std::uint32_t(r.Int(0, 0));
                after.goal = std::uint32_t(r.Int(0, 1));
                after.progress = std::uint32_t(r.Int(0, 2));
            } else {
                after.completions = after.progress = 0;
                after.goal = game::winter::MissionGoal(ref.conditionType, ref.conditionLevel, ref.condition, online);
            }
            if (after.goal == 0) after.goal = game::winter::MissionGoal(ref.conditionType, ref.conditionLevel, ref.condition, online);
            const game::winter::MissionStep step = game::winter::CompleteMission(std::uint64_t(after.progress) + amount, after.goal);
            completed = step.completions;
            after.completions += step.completions;
            after.progress = step.progress;
            if (step.completions > 0) after.goal = game::winter::MissionGoal(ref.conditionType, ref.conditionLevel, ref.condition, online);
            return SaveServerEvent(t, after, error);
        },
        error);
}

int OnlinePlayers(Database& db) {
    const QueryResult r = db.Query("SELECT count(*) FROM sr_online_sessions");
    return r.Ok() && r.Rows() == 1 ? int(r.Int(0, 0)) : 0;
}

bool SaveServerEventBonus(Database& db, const ServerEventBonus& b, std::string& error) {
    const QueryResult r = db.Query("INSERT INTO sr_server_event_bonus (rewardid, missionid, expratio, spratio, ends) VALUES ($1, $2, $3, $4, $5) "
                                   "ON CONFLICT (rewardid) DO UPDATE SET missionid = EXCLUDED.missionid, expratio = EXCLUDED.expratio, "
                                   "spratio = EXCLUDED.spratio, ends = EXCLUDED.ends",
                                   {std::int64_t(b.rewardId), std::int64_t(b.mission), b.expRatio, b.spRatio, b.ends});
    if (!r.Ok()) error = r.Error();
    return r.Ok();
}

bool LoadServerEventBonus(Database& db, std::vector<ServerEventBonus>& out, std::string& error) {
    out.clear();
    const QueryResult r = db.Query("SELECT rewardid, missionid, expratio, spratio, ends FROM sr_server_event_bonus");
    if (!r.Ok()) {
        error = r.Error();
        return false;
    }
    for (int i = 0; i < r.Rows(); ++i) {
        out.push_back({std::uint32_t(r.Int(i, 0)), std::uint32_t(r.Int(i, 1)), int(r.Int(i, 2)), int(r.Int(i, 3)), r.Int(i, 4)});
    }
    return true;
}

} // namespace sr::server
