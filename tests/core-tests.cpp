// Tests for src/core: the aggregation, the template's formulas, the catalogue
// and the protocol. No OBS, no network; Qt Core only.
//
//   cmake --build build_macos --config RelWithDebInfo --target bss-core-tests
//   build_macos/RelWithDebInfo/bss-core-tests

#include "core/catalog.h"
#include "core/layout.h"
#include "core/protocol.h"
#include "core/rating.h"
#include "core/session.h"
#include "core/table.h"

#include <QFile>
#include <QJsonDocument>
#include <QTimeZone>

#include <cmath>
#include <limits>
#include <cstdio>
#include <functional>
#include <vector>

using namespace bss;

namespace {

int failures = 0;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			++failures;                                              \
		}                                                                \
	} while (0)

bool near(double a, double b)
{
	return std::fabs(a - b) < 1e-9;
}

BattleRecord record(qint64 id, int tank, const char *date, const QJsonObject &all)
{
	BattleRecord r;
	const QJsonObject obj{{"id", static_cast<double>(id)},
			      {"tank_id", tank},
			      {"date", QString::fromLatin1(date)},
			      {"count", 1},
			      {"approximate", false},
			      {"values", QJsonObject{{"all", all}, {"frags", 99}}}};
	BattleRecord::fromJson(obj, r);
	return r;
}

QJsonObject battle(int wins, int damage, int hits, int shots, int survived, int frags)
{
	return {{"battles", 1},   {"wins", wins},         {"damage_dealt", damage},
		{"hits", hits},   {"shots", shots},       {"survived_battles", survived},
		{"frags", frags}, {"nickname", "ignored"}};
}

void testSessionSumsAndDeduplicates()
{
	Session s;
	CHECK(s.add(record(10, 3089, "2026-09-29T17:00:00Z", battle(1, 2000, 7, 9, 1, 2))));
	CHECK(s.add(record(11, 3089, "2026-09-29T17:10:00Z", battle(0, 1000, 3, 9, 0, 0))));
	CHECK(s.add(record(12, 49, "2026-09-29T17:20:00Z", battle(1, 3000, 5, 5, 1, 3))));
	// A resumed connection may send a record again; it counts once.
	CHECK(!s.add(record(11, 3089, "2026-09-29T17:10:00Z", battle(0, 1000, 3, 9, 0, 0))));

	CHECK(s.lastId() == 12);
	CHECK(near(s.totals().value("battles"), 3));
	CHECK(near(s.totals().value("damage_dealt"), 6000));
	CHECK(near(s.tanks().value(3089).counters.value("battles"), 2));
	CHECK(near(s.tanks().value(3089).counters.value("hits"), 10));
	// Only `values.all` is read; a sibling field of the same name is not.
	CHECK(near(s.totals().value("frags"), 5));
	// Strings are not counters.
	CHECK(!s.totals().values().contains("nickname"));

	const auto recent = s.ordered(Session::Order::LastPlayed);
	CHECK(recent.size() == 2 && recent[0].tankId == 49);
	const auto most = s.ordered(Session::Order::Battles);
	CHECK(most.size() == 2 && most[0].tankId == 3089);

	s.clear();
	CHECK(s.isEmpty() && s.lastId() == 0 && s.totals().isEmpty());
}

void testRecordRejectsMissingIds()
{
	BattleRecord r;
	CHECK(!BattleRecord::fromJson(QJsonObject{{"tank_id", 1}}, r));
	CHECK(!BattleRecord::fromJson(QJsonObject{{"id", 1}}, r));
}

double evalExpr(const char *text, const Counters &c)
{
	QString error;
	auto e = Expression::parse(QString::fromLatin1(text), &error);
	if (!e) {
		std::printf("  parse error for %s: %s\n", text, qPrintable(error));
		++failures;
		return NAN;
	}
	return e->eval(c);
}

void testExpressions()
{
	Counters c;
	c.add(QJsonObject{{"battles", 4}, {"wins", 3}, {"hits", 0}, {"shots", 0}});

	CHECK(near(evalExpr("wins / battles * 100", c), 75));
	CHECK(near(evalExpr("1 + 2 * 3", c), 7));
	CHECK(near(evalExpr("(1 + 2) * 3", c), 9));
	CHECK(near(evalExpr("-wins + 10", c), 7));
	CHECK(near(evalExpr("battles - wins - 1", c), 0));
	CHECK(near(evalExpr("0.5 * battles", c), 2));
	// As in the application: nothing to divide by is 0, not NaN.
	CHECK(near(evalExpr("hits / shots * 100", c), 0));
	CHECK(near(evalExpr("unknown_counter + 1", c), 1));

	QString error;
	CHECK(!Expression::parse("wins /", &error) && !error.isEmpty());
	CHECK(!Expression::parse("(wins", &error));
	CHECK(!Expression::parse("wins battles", &error));
	CHECK(!Expression::parse("", &error));
}

void testLayoutFile()
{
	QFile f(QStringLiteral(BSS_SOURCE_DIR "/data/layout.json"));
	CHECK(f.open(QIODevice::ReadOnly));
	Layout layout;
	QString error;
	CHECK(Layout::fromJson(f.readAll(), layout, &error));
	if (!error.isEmpty())
		std::printf("  layout.json: %s\n", qPrintable(error));

	QStringList ids;
	for (const Column &c : layout.columns())
		ids << c.id;
	for (const char *id :
	     {"class", "tier", "name", "battles", "winrate", "damage", "accuracy", "survival", "frags"})
		CHECK(ids.contains(QString::fromLatin1(id)));

	// The shipped formulas give the application's numbers.
	Counters c;
	c.add(battle(1, 2000, 7, 10, 1, 2));
	c.add(battle(0, 1000, 3, 10, 0, 1));
	auto value = [&](const char *id) -> double {
		for (const Column &col : layout.columns())
			if (col.id == QLatin1String(id))
				return col.expr->eval(c);
		return NAN;
	};
	CHECK(near(value("battles"), 2));
	CHECK(near(value("winrate"), 50));
	CHECK(near(value("damage"), 1500));
	CHECK(near(value("accuracy"), 50));
	CHECK(near(value("survival"), 50));
	CHECK(near(value("frags"), 1.5));
}

void testLayoutErrors()
{
	Layout l;
	QString error;
	CHECK(!Layout::fromJson("{}", l, &error));
	CHECK(!Layout::fromJson(R"({"version":1,"columns":[{"id":"a","expr":"1 +"}]})", l, &error));
	CHECK(!Layout::fromJson(R"({"version":1,"columns":[{"id":"a","expr":"1"},{"id":"a","expr":"2"}]})", l, &error));
	CHECK(!Layout::fromJson(R"({"version":1,"columns":[{"id":"a","kind":"sparkline"}]})", l, &error));
	CHECK(Layout::fromJson(R"({"version":1,"columns":[{"id":"a","expr":"xp / battles"}]})", l, &error));
}

void testRoman()
{
	CHECK(romanTier(1) == "I");
	CHECK(romanTier(4) == "IV");
	CHECK(romanTier(8) == "VIII");
	CHECK(romanTier(9) == "IX");
	CHECK(romanTier(10) == "X");
	CHECK(romanTier(0).isEmpty());
	CHECK(romanTier(11) == "11");
}

void testCatalog()
{
	const QByteArray manifest = R"({"schema_version":1,"revision":3,
		"catalog":{"url":"https://cdn.appkramp.com/content/data/vehicles.v1.json",
		"sha256":"104F8D98497279B12CA9219AB89C1A2384CE9A9120DAEAC3B13DA37E5292A5C1"}})";
	CatalogPointer p;
	CHECK(Catalog::parseManifest(manifest, p));
	CHECK(p.revision == 3 && p.sha256.startsWith("104f8d"));
	CHECK(!Catalog::parseManifest(R"({"schema_version":2})", p));

	const QByteArray json = R"({"schema_version":1,"revision":1,"vehicles":{
		"1":{"tier":5,"type":"mediumTank","names":{"en":"T-34","ru":"Т-34","uk":"T-34"}},
		"49":{"tier":8,"type":"mediumTank","names":{"ru":"Type 59"}}}})";
	Catalog cat;
	CHECK(Catalog::parse(json, cat));
	CHECK(cat.size() == 2);
	CHECK(cat.find(1) && cat.find(1)->name("ru") == QString::fromUtf8("Т-34"));
	CHECK(cat.find(1)->name("pl") == "T-34");
	CHECK(cat.find(49)->name("en") == "Type 59");
	CHECK(cat.find(49)->tier == 8);
	CHECK(cat.find(2) == nullptr);
}

void testProtocol()
{
	const QJsonObject hello = QJsonDocument::fromJson(protocol::hello("ovk_x", "test")).object();
	CHECK(hello.value("type") == "hello" && hello.value("protocol") == 2 && hello.value("key") == "ovk_x");
	CHECK(QJsonDocument::fromJson(protocol::hello("k", "t", 1)).object().value("protocol") == 1);

	const QDateTime since(QDate(2026, 9, 29), QTime(0, 0), QTimeZone(3 * 3600));
	const QJsonObject sub = QJsonDocument::fromJson(protocol::subscribe(0, "eu", since, 42)).object();
	CHECK(sub.value("since") == "2026-09-28T21:00:00Z");
	CHECK(sub.value("after_id").toInteger() == 42);
	CHECK(sub.value("realm") == "eu");
	// The key's own account goes without an id, as protocol 1 expects.
	CHECK(!sub.contains("account_id"));
	const QJsonObject other = QJsonDocument::fromJson(protocol::subscribe(2512345678, "asia", since, 0)).object();
	CHECK(other.value("account_id").toInteger() == 2512345678);
	const QJsonObject unsub = QJsonDocument::fromJson(protocol::unsubscribe(512345678, "eu")).object();
	CHECK(unsub.value("type") == "unsubscribe" && unsub.value("account_id").toInteger() == 512345678 &&
	      unsub.value("realm") == "eu");

	protocol::Message m;
	CHECK(protocol::parse(R"({"type":"welcome","protocol":2,"account":{"account_id":7,"realms":["eu"]},
		"max_extra_accounts":10,"realms":["eu","com","asia"]})",
			      m));
	CHECK(m.maxExtraAccounts == 10 && m.serverRealms.size() == 3 && m.account.realms == QStringList({"eu"}));
	CHECK(protocol::parse(R"({"type":"subscribed","account_id":512345678,"realm":"eu","nickname":"P",
		"clan_tag":"C","collecting":true,"has_reading":false})",
			      m));
	CHECK(m.type == protocol::Message::Type::Subscribed && m.accountId == 512345678 && m.realm == "eu");
	CHECK(m.nickname == "P" && m.clanTag == "C" && m.collecting && !m.hasReading);
	CHECK(protocol::parse(R"({"type":"battles","account_id":512345678,"realm":"eu","battles":[]})", m));
	CHECK(m.type == protocol::Message::Type::Battles && m.accountId == 512345678);
	CHECK(protocol::parse(R"({"type":"error","code":"too_many_accounts","fatal":false,
		"account_id":5,"realm":"com"})",
			      m));
	CHECK(m.type == protocol::Message::Type::Error && !m.fatal && m.accountId == 5 && m.realm == "com");
	CHECK(protocol::parse(R"({"type":"unsubscribed","account_id":5,"realm":"com"})", m));
	CHECK(m.type == protocol::Message::Type::Unsubscribed);

	CHECK(protocol::parse(
		R"({"type":"welcome","protocol":1,"account":{"account_id":7,"nickname":"N","realms":["eu","com"]}})",
		m));
	CHECK(m.type == protocol::Message::Type::Welcome && m.account.accountId == 7);
	CHECK(m.account.realms == QStringList({"eu", "com"}));

	CHECK(protocol::parse(R"({"type":"history","realm":"eu","has_more":true,"battles":[
		{"id":5,"tank_id":1,"date":"2026-09-29T10:00:00Z","count":1,"values":{"all":{"battles":1}}},
		{"tank_id":1}]})",
			      m));
	CHECK(m.type == protocol::Message::Type::History && m.hasMore && m.battles.size() == 1);
	CHECK(m.battles[0].date == QDateTime(QDate(2026, 9, 29), QTime(10, 0), QTimeZone::UTC));

	CHECK(protocol::parse(R"({"type":"error","code":"key_invalid","fatal":true})", m));
	CHECK(m.type == protocol::Message::Type::Error && m.fatal && m.errorCode == "key_invalid");

	CHECK(protocol::parse(R"({"type":"something_new"})", m));
	CHECK(m.type == protocol::Message::Type::Unknown);
	CHECK(!protocol::parse("not json", m));
	CHECK(!protocol::parse(R"({"no":"type"})", m));
}

void testKeysAndBackoff()
{
	CHECK(protocol::looksLikeKey("ovk_0123456789abcdefghijABCDEFGHIJ-_"));
	CHECK(!protocol::looksLikeKey("ovk_short"));
	CHECK(!protocol::looksLikeKey(" ovk_0123456789abcdefghijABCDEFGHIJ-_"));

	// What gets pasted around a key.
	const QString key = "ovk_qOKWbBpk4iXB6MLhbGHj9xcVc0zZCj99sec-0DrY45s";
	CHECK(protocol::extractKey(key) == key);
	CHECK(protocol::extractKey(QString::fromUtf8("\u200b") + key + QString::fromUtf8("\u200b")) == key);
	CHECK(protocol::extractKey(QString::fromUtf8("\u00a0«") + key + QString::fromUtf8("»\r\n")) == key);
	CHECK(protocol::extractKey("Key: " + key + " (copy it)") == key);
	CHECK(protocol::extractKey("  not a key  ") == "not a key");

	CHECK(protocol::reconnectDelayMs(0, 0) == 1000);
	CHECK(protocol::reconnectDelayMs(3, 0) == 8000);
	CHECK(protocol::reconnectDelayMs(20, 0) == 60000);
	CHECK(protocol::reconnectDelayMs(20, 1) == 72000);
}

void testStartOfLocalDay()
{
	const QDateTime now = QDateTime(QDate(2026, 9, 29), QTime(23, 59, 30));
	const QDateTime start = protocol::startOfLocalDay(now);
	CHECK(start.date() == QDate(2026, 9, 29) && start.time() == QTime(0, 0));
}

Layout shippedLayout()
{
	QFile f(QStringLiteral(BSS_SOURCE_DIR "/data/layout.json"));
	f.open(QIODevice::ReadOnly);
	Layout layout;
	Layout::fromJson(f.readAll(), layout, nullptr);
	return layout;
}

void testTable()
{
	const Layout layout = shippedLayout();
	Catalog cat;
	Catalog::parse(R"({"schema_version":1,"revision":1,"vehicles":{
		"3089":{"tier":8,"type":"heavyTank","names":{"en":"Heavy","ru":"Тяж"}},
		"49":{"tier":10,"type":"mediumTank","names":{"en":"Medium"}}}})",
		       cat);
	Session s;
	s.add(record(1, 3089, "2026-09-29T17:00:00Z", battle(1, 2000, 7, 10, 1, 2)));
	s.add(record(2, 3089, "2026-09-29T17:10:00Z", battle(0, 1001, 3, 10, 0, 1)));
	s.add(record(3, 49, "2026-09-29T17:20:00Z", battle(1, 3000, 5, 5, 1, 3)));
	s.add(record(4, 7777, "2026-09-29T17:30:00Z", battle(0, 100, 0, 0, 0, 0)));

	TableOptions o;
	o.columns = {"class", "tier", "name", "battles", "winrate", "damage", "accuracy"};
	o.language = "ru";
	auto tr = [](const QString &key) {
		return QStringLiteral("<%1>").arg(key);
	};

	Table t = buildTable(layout, s, cat, o, tr);
	CHECK(t.columns == 7);
	CHECK(t.columnIds == QStringList({"class", "tier", "name", "battles", "winrate", "damage", "accuracy"}));
	CHECK(t.identity == QList<bool>({true, true, true, false, false, false, false}));
	CHECK(t.stretch == QList<bool>({false, false, true, false, false, false, false}));
	CHECK(t.samples ==
	      QStringList({"", "VIII", "", "8888", QString::fromUtf8("888,88%"), "8888", QString::fromUtf8("888,8%")}));
	CHECK(t.header.size() == 7 && t.header[1].text == "<Overlay.Col.Tier>" && t.header[0].text.isEmpty());
	CHECK(t.rows.size() == 3);
	// Most recent first; an unknown vehicle still gets a row.
	CHECK(t.rows[0][2].text == "#7777" && t.rows[0][0].text.isEmpty() && t.rows[0][1].text.isEmpty());
	CHECK(t.rows[1][2].text == "Medium" && t.rows[1][1].text == "X" && t.rows[1][0].text == "mediumTank");
	CHECK(t.rows[2][2].text == QString::fromUtf8("Тяж") && t.rows[2][1].text == "VIII");
	// Russian decimal comma, no thousands separator.
	CHECK(t.rows[2][3].text == "2" && t.rows[2][4].text == QString::fromUtf8("50,00%"));
	CHECK(t.rows[2][4].value == 50.0 && !t.rows[2][2].value);
	CHECK(t.rows[2][5].text == "1500" || t.rows[2][5].text == "1501"); // 1500.5 rounds either way
	CHECK(t.rows[0][6].text == QString::fromUtf8("0,0%"));             // no shots: 0, as in the app
	CHECK(t.total.size() == 7 && t.total[2].text == "<Overlay.Total>" && t.total[3].text == "4");
	CHECK(t.total[4].text == QString::fromUtf8("50,00%"));

	o.language = "en";
	o.rows = TableOptions::Rows::Selected;
	o.selectedTanks = {49};
	o.showHeader = false;
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.header.isEmpty() && t.rows.size() == 1 && t.rows[0][2].text == "Medium");
	CHECK(t.rows[0][4].text == "100.00%");

	o.rows = TableOptions::Rows::TotalsOnly;
	o.showTotal = false; // totals-only shows the total row regardless
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows.isEmpty() && !t.total.isEmpty());

	o.rows = TableOptions::Rows::All;
	o.showTotal = true;
	o.maxRows = 2;
	o.sortBy = "battles";
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows.size() == 2 && t.rows[0][2].text == "Heavy");
	o.maxRows = 0;

	// Any column sorts, either way; ties keep the most recent first.
	o.sortBy = "damage";
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows.size() == 3 && t.rows[0][2].text == "Medium" && t.rows[2][2].text == "#7777");
	o.ascending = true;
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows[0][2].text == "#7777" && t.rows[2][2].text == "Medium");
	o.sortBy = "tier";
	o.ascending = false;
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows[0][1].text == "X" && t.rows[1][1].text == "VIII" && t.rows[2][2].text == "#7777");
	o.sortBy = "name";
	o.ascending = true;
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows[0][2].text == "#7777" && t.rows[1][2].text == "Heavy" && t.rows[2][2].text == "Medium");
	o.sortBy = "no_such_column"; // falls back to the most recent first
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows[0][2].text == "#7777");
	o.sortBy.clear();
	o.ascending = false;

	// Columns come in the order given, not the layout's.
	o.showHeader = true;
	o.columns = {"battles", "name", "tier"};
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows[0].size() == 3 && t.rows[0][0].text == "1" && t.rows[0][1].text == "#7777");
	CHECK(t.header[0].text == "<Overlay.Col.Battles>");
	CHECK(t.total[1].text == "<Overlay.Total>" && t.total[0].text == "4");

	// "Total" moves to the last column before the values when the name is hidden.
	o.columns = {"class", "tier", "battles"};
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.total[1].text == "<Overlay.Total>" && t.total[0].text.isEmpty());

	// No battles yet: dashes, not zeros that look like results.
	Session empty;
	o.columns = {"name", "winrate"};
	t = buildTable(layout, empty, cat, o, tr);
	CHECK(t.rows.isEmpty() && t.total[1].text == QString::fromUtf8("\u2014"));
}

void testGrouping()
{
	const Layout layout = shippedLayout();
	Catalog cat;
	Catalog::parse(R"({"schema_version":1,"revision":1,"vehicles":{
		"1":{"tier":8,"type":"heavyTank","names":{"en":"H8"}},
		"2":{"tier":8,"type":"mediumTank","names":{"en":"M8"}},
		"3":{"tier":10,"type":"heavyTank","names":{"en":"H10"}},
		"4":{"tier":8,"type":"heavyTank","names":{"en":"H8b"}}}})",
		       cat);
	Session s;
	s.add(record(1, 1, "2026-09-29T17:00:00Z", battle(1, 2000, 1, 1, 1, 1)));
	s.add(record(2, 2, "2026-09-29T17:10:00Z", battle(0, 1000, 1, 1, 0, 0)));
	s.add(record(3, 3, "2026-09-29T17:20:00Z", battle(1, 3000, 1, 1, 1, 2)));
	s.add(record(4, 4, "2026-09-29T17:30:00Z", battle(1, 1000, 1, 1, 0, 1)));
	s.add(record(5, 1, "2026-09-29T17:40:00Z", battle(0, 3000, 1, 1, 0, 0)));
	auto tr = [](const QString &key) {
		return key;
	};

	TableOptions o;
	o.language = "en";
	o.showHeader = false;
	o.showTotal = false;

	// By tier: VIII (four battles, three vehicles), then X; the most recent first.
	o.columns = {"tier", "battles", "damage"};
	Table t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows.size() == 2);
	CHECK(t.rows[0][0].text == "VIII" && t.rows[0][1].text == "4" && t.rows[0][2].text == "1750");
	CHECK(t.rows[1][0].text == "X" && t.rows[1][1].text == "1");

	// By class: heavy (four battles over tiers VIII and X), then medium.
	o.columns = {"class", "battles"};
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows.size() == 2);
	CHECK(t.rows[0][0].kind == Cell::Kind::ClassIcon && t.rows[0][0].text == "heavyTank" &&
	      t.rows[0][1].text == "4");
	CHECK(t.rows[1][0].text == "mediumTank" && t.rows[1][1].text == "1");

	// By class and tier together.
	o.columns = {"class", "tier", "battles"};
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows.size() == 3);
	CHECK(t.rows[0][0].text == "heavyTank" && t.rows[0][1].text == "VIII" && t.rows[0][2].text == "3");

	// The name brings back one row per vehicle.
	o.columns = {"tier", "name", "battles"};
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows.size() == 4);

	// Sorting applies to the groups; selection filters before grouping.
	o.columns = {"tier", "battles"};
	o.sortBy = "tier";
	o.ascending = true;
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows[0][0].text == "VIII" && t.rows[1][0].text == "X");
	o.sortBy.clear();
	o.ascending = false;
	o.rows = TableOptions::Rows::Selected;
	o.selectedTanks = {1, 3};
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows.size() == 2 && t.rows[0][0].text == "VIII" && t.rows[0][1].text == "2");
	o.rows = TableOptions::Rows::All;

	// Nothing tells rows apart: only the total remains.
	o.columns = {"battles", "winrate"};
	o.showTotal = true;
	t = buildTable(layout, s, cat, o, tr);
	CHECK(t.rows.isEmpty() && t.total.size() == 2 && t.total[0].text == "5");
}

void testRanges()
{
	const double inf = std::numeric_limits<double>::infinity();
	// The defaults the streamer asked for, on the win rate.
	const Layout layout = shippedLayout();
	QList<ValueRange> wr;
	for (const Column &c : layout.columns())
		if (c.id == "winrate")
			wr = c.ranges;
	CHECK(wr.size() == 5 && std::isinf(wr[0].from) && wr[0].from < 0 && wr[1].from == 45);
	CHECK(rangeColor(wr, 44.99) == "#ff0000");
	CHECK(rangeColor(wr, 45) == "#bbbbbb");
	CHECK(rangeColor(wr, 49.99) == "#bbbbbb");
	CHECK(rangeColor(wr, 50) == "#a8e689");
	CHECK(rangeColor(wr, 60) == "#72d1ff");
	CHECK(rangeColor(wr, 69.99) == "#72d1ff");
	CHECK(rangeColor(wr, 70) == "#9989e6");
	CHECK(rangeColor(wr, 100) == "#9989e6");
	CHECK(rangeColor({}, 50).isEmpty());

	// The settings string: sorted on reading, the first band unbounded.
	const QList<ValueRange> parsed = parseRanges("60:#00FF00; 30:#0000ff;-:#ff0000;junk;10:notacolour");
	CHECK(parsed.size() == 3 && parsed[0].from == -inf && parsed[0].color == "#ff0000");
	CHECK(parsed[1].from == 30 && parsed[2].from == 60 && parsed[2].color == "#00ff00");
	CHECK(formatRanges(parsed) == "-:#ff0000;30:#0000ff;60:#00ff00");
	CHECK(parseRanges(formatRanges(wr)) == wr);
	CHECK(parseRanges("").isEmpty());
	// One band only: everything gets its colour.
	CHECK(rangeColor(parseRanges("50:#123456"), -5) == "#123456");
}

void testColumnOrder()
{
	const Layout layout = shippedLayout();
	const QStringList all = orderedColumnIds(layout, {});
	CHECK(all.size() == layout.columns().size() && all.first() == "class");

	const QStringList saved = orderedColumnIds(layout, {"damage", "gone", "name", "damage"});
	CHECK(saved.size() == all.size());
	CHECK(saved[0] == "damage" && saved[1] == "name" && saved[2] == "class");
	CHECK(!saved.contains("gone"));
}

BattleRecord rated(qint64 id, int season, std::optional<double> before, const QJsonObject &all)
{
	BattleRecord r;
	const QJsonObject obj{
		{"id", static_cast<double>(id)},
		{"tank_id", QJsonValue::Null},
		{"date", QDateTime::fromSecsSinceEpoch(1798137000 + id % 1000, QTimeZone::UTC).toString(Qt::ISODate)},
		{"season", season ? QJsonValue(season) : QJsonValue(QJsonValue::Null)},
		{"rating_before", before ? QJsonValue(*before) : QJsonValue(QJsonValue::Null)},
		{"values", QJsonObject{{"all", all}}}};
	CHECK(BattleRecord::fromJson(obj, r, true));
	return r;
}

// The messages as the server's docs/overlay.md gives them.
void testRatingProtocol()
{
	using namespace protocol;
	Message m;
	CHECK(parse(R"({"type":"welcome","protocol":2,"modes":["random","rating"],"account":{}})", m) && m.ratingMode);
	CHECK(parse(R"({"type":"welcome","protocol":2,"account":{}})", m) && !m.ratingMode);

	const QDateTime since = QDateTime::fromString("2026-12-24T18:00:00Z", Qt::ISODate);
	const auto json = [](const QByteArray &b) {
		return QJsonDocument::fromJson(b).object();
	};
	CHECK(json(subscribe(5, "eu", since, 7, true)).value("mode") == "rating");
	CHECK(!json(subscribe(5, "eu", since, 7)).contains("mode"));
	CHECK(json(unsubscribe(5, "eu", true)).value("mode") == "rating");
	CHECK(!json(unsubscribe(5, "eu")).contains("mode"));

	CHECK(parse(R"({"type":"rating","account_id":512345678,"realm":"eu","mode":"rating","season":74,"played":true,
		"rating":4512.4,"best_rating":4600.1,"calibration_left":0,"place":18250,"players":63091,
		"updated_at":"2026-12-24T18:31:31Z"})",
		    m));
	CHECK(m.type == Message::Type::Rating && m.rating && m.accountId == 512345678 && m.standing.known);
	CHECK(m.standing.season == 74 && m.standing.played && near(*m.standing.rating, 4512.4));
	CHECK(*m.standing.place == 18250 && m.standing.players == 63091);
	CHECK(parse(R"({"type":"rating","mode":"rating","season":74,"played":true,"rating":null,"place":null,
		"calibration_left":3,"players":63091})",
		    m));
	CHECK(!m.standing.rating && !m.standing.place && m.standing.calibrationLeft == 3);
	CHECK(parse(
		R"({"type":"rating","mode":"rating","season":null,"played":false,"rating":null,"calibration_left":null,
		"place":null,"players":0})",
		m));
	CHECK(m.standing.known && m.standing.season == 0 && !m.standing.played);

	// Ids are microseconds: exact in a double. The vehicle may be unknown.
	CHECK(parse(R"({"type":"history","mode":"rating","realm":"eu","has_more":false,"battles":[
		{"id":1798137091482113,"tank_id":null,"date":"2026-12-24T18:31:07Z","count":1,"season":74,
		 "rating_before":4500,"rating_after":4512.4,"values":{"all":{"battles":1}}},
		{"id":1798137091482114,"tank_id":23681,"date":"2026-12-24T18:41:07Z","count":1,"season":null,
		 "rating_before":null,"rating_after":null,"values":{"all":{"battles":1}}}]})",
		    m));
	CHECK(m.battles.size() == 2 && m.battles[0].id == 1798137091482113LL && m.battles[0].tankId == 0);
	CHECK(m.battles[0].season == 74 && near(*m.battles[0].ratingBefore, 4500));
	CHECK(m.battles[1].season == 0 && !m.battles[1].ratingBefore);
	// A regular battle still needs its vehicle.
	CHECK(parse(R"({"type":"battles","realm":"eu","battles":[{"id":5,"tank_id":null,"values":{"all":{}}}]})", m));
	CHECK(m.battles.isEmpty() && !m.rating);
}

void testLeagues()
{
	RatingStanding s;
	CHECK(leagueOf(s) == League::None);
	s.known = true;
	s.season = 74;
	CHECK(leagueOf(s) == League::None);
	s.played = true;
	CHECK(leagueOf(s) == League::Silver); // hidden: below 3000
	const std::pair<double, League> cases[] = {{3000, League::Gold},        {3999.9, League::Gold},
						   {3999.96, League::Platinum}, {4000, League::Platinum},
						   {4999.9, League::Platinum},  {5000, League::Diamond}};
	for (const auto &[rating, league] : cases) {
		s.rating = rating;
		CHECK(leagueOf(s) == league);
	}
}

void testRatingBattles()
{
	RatingBattles b;
	CHECK(b.isEmpty() && b.lastId() == 0);
	CHECK(b.add(rated(1798137091000001, 73, 4900, battle(1, 9000, 1, 1, 1, 1))));
	CHECK(b.add(rated(1798137091000003, 74, 4440, battle(0, 1000, 1, 1, 0, 0))));
	CHECK(b.add(rated(1798137091000002, 74, 4425.4, battle(1, 3000, 1, 1, 1, 2))));
	CHECK(!b.add(rated(1798137091000002, 74, 4425.4, battle(1, 3000, 1, 1, 1, 2))));
	CHECK(b.lastId() == 1798137091000003);

	// The current season's only; the change is from its first battle.
	RatingBattles::Summary s = b.summary(74);
	CHECK(near(s.totals.value("battles"), 2) && near(s.totals.value("damage_dealt"), 4000));
	CHECK(s.start && near(*s.start, 4425.4) && s.lastBattle.isValid());
	CHECK(b.summary(75).totals.isEmpty() && !b.summary(75).start && !b.summary(75).lastBattle.isValid());

	// A record over two seasons counts, but the change is then not known.
	b.add(rated(1798137091000004, 0, {}, battle(1, 2000, 1, 1, 1, 1)));
	s = b.summary(74);
	CHECK(near(s.totals.value("battles"), 3) && !s.start);
	b.clear();
	CHECK(b.isEmpty() && b.lastId() == 0);
}

void testRatingCard()
{
	const Layout layout = shippedLayout();
	const Translate tr = [](const QString &key) {
		return key.section('.', -1) + (key.endsWith("Place") ? " %1 %2" : " %1");
	};
	RatingOptions o;
	o.columns = {"damage", "winrate", "name", "gone"};
	RatingStanding s;
	RatingBattles b;

	RatingCard c = buildRatingCard(layout, s, b, o, tr);
	CHECK(c.rating == QString::fromUtf8("—") && !c.value && c.league == League::None);
	// Only the layout's value columns, in the order asked for.
	CHECK(c.stats.size() == 2 && c.stats[0].id == "damage" && c.stats[1].id == "winrate");
	CHECK(c.stats[0].cell.text == QString::fromUtf8("—"));

	s.known = s.played = true;
	s.season = 74;
	s.rating = 4512.4;
	s.place = 18250;
	s.players = 63091;
	b.add(rated(1, 74, 4425.4, battle(1, 3000, 1, 1, 1, 2)));
	c = buildRatingCard(layout, s, b, o, tr);
	// 4512 − 4425, the numbers as they are shown.
	CHECK(c.rating == "4512" && near(*c.value, 4512) && c.change == "+87" && c.changeSign == 1);
	CHECK(c.line == "Place 18,250 63,091" && c.fact == "18,250" && c.league == League::Platinum);
	CHECK(c.progress && near(*c.progress, 0.5124) && c.progressText == "ToDiamond 488");
	CHECK(c.stats[0].cell.text == "3000" && near(*c.stats[1].cell.value, 100));

	s.rating = 4400;
	c = buildRatingCard(layout, s, b, o, tr);
	CHECK(c.change == QString::fromUtf8("−25") && c.changeSign == -1);
	s.rating = 4425.1;
	CHECK(buildRatingCard(layout, s, b, o, tr).change == "0");

	// The top league has no next one; what is switched off is left out.
	s.rating = 5310;
	CHECK(!buildRatingCard(layout, s, b, o, tr).progress);
	s.rating = 3240;
	s.calibrationLeft = 4;
	c = buildRatingCard(layout, s, b, o, tr);
	CHECK(c.line == "Calibration 4" && c.fact == "4" && c.progressText == "ToPlatinum 760");
	o.showPlace = o.showProgress = false;
	c = buildRatingCard(layout, s, b, o, tr);
	CHECK(c.line.isEmpty() && c.fact.isEmpty() && !c.progress);
	o.showPlace = o.showProgress = true;

	// Hidden: no number and no change, but below every threshold.
	s.calibrationLeft = 0;
	s.rating.reset();
	s.place.reset();
	c = buildRatingCard(layout, s, b, o, tr);
	CHECK(c.rating == "Hidden %1" && !c.isNumber && c.value && near(*c.value, 0) && c.change.isEmpty());
	CHECK(rangeColor(parseRanges("-:#111111;3000:#222222"), *c.value) == "#111111");
	s.played = false;
	c = buildRatingCard(layout, s, {}, o, tr);
	CHECK(c.rating == "None %1" && !c.value && c.line == "Season 74" && c.league == League::None);
}

} // namespace

int main()
{
	const std::vector<std::pair<const char *, std::function<void()>>> tests = {
		{"session sums and deduplicates", testSessionSumsAndDeduplicates},
		{"record rejects missing ids", testRecordRejectsMissingIds},
		{"expressions", testExpressions},
		{"layout.json", testLayoutFile},
		{"layout errors", testLayoutErrors},
		{"roman tiers", testRoman},
		{"catalogue", testCatalog},
		{"protocol", testProtocol},
		{"keys and backoff", testKeysAndBackoff},
		{"start of local day", testStartOfLocalDay},
		{"table", testTable},
		{"grouping", testGrouping},
		{"value ranges", testRanges},
		{"column order", testColumnOrder},
		{"rating protocol", testRatingProtocol},
		{"rating leagues", testLeagues},
		{"rating battles", testRatingBattles},
		{"rating card", testRatingCard},
	};
	for (const auto &[name, fn] : tests) {
		const int before = failures;
		fn();
		std::printf("%s %s\n", failures == before ? "ok  " : "FAIL", name);
	}
	std::printf(failures ? "\n%d check(s) failed\n" : "\nall passed\n", failures);
	return failures ? 1 : 0;
}
