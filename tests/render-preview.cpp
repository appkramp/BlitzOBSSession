// Paints an overlay into a PNG, to look at the renderer without OBS.
//
//   render-preview <vehicles.json> <out.png> [ru|en|uk] [font px] [inside|top] [min width]
//   render-preview rating <out.png> [ru|en|uk] [font px] [min width]
//
// The second paints the rating card and strip in every state. BSS_LEAGUES=<dir>
// takes the emblems from a directory with a leagues.json.

#include "core/rating.h"
#include "core/table.h"
#include "emblems.h"
#include "render.h"

#include <QFile>
#include <QGuiApplication>
#include <QJsonObject>
#include <QMap>
#include <QPainter>

#include <cstdio>

using namespace bss;

namespace {

Layout shippedLayout()
{
	QFile f(QStringLiteral(BSS_SOURCE_DIR "/data/layout.json"));
	f.open(QIODevice::ReadOnly);
	Layout layout;
	Layout::fromJson(f.readAll(), layout, nullptr);
	return layout;
}

// The overlay's texts from the plugin's own locale file.
Translate translation(const QString &lang)
{
	const QString name = lang == "ru" ? "ru-RU" : lang == "uk" ? "uk-UA" : "en-US";
	QFile f(QStringLiteral(BSS_SOURCE_DIR "/data/locale/%1.ini").arg(name));
	f.open(QIODevice::ReadOnly);
	QMap<QString, QString> texts;
	for (const QString &line : QString::fromUtf8(f.readAll()).split('\n')) {
		const qsizetype eq = line.indexOf('=');
		if (eq > 0)
			texts.insert(line.left(eq), line.mid(eq + 2).chopped(1));
	}
	return [texts](const QString &key) {
		return texts.value(key, key);
	};
}

QImage checkerboard(int width, int height)
{
	QImage canvas(width, height, QImage::Format_ARGB32_Premultiplied);
	QPainter p(&canvas);
	for (int y = 0; y < height; y += 20)
		for (int x = 0; x < width; x += 20)
			p.fillRect(x, y, 20, 20, ((x + y) / 20) % 2 ? QColor(70, 86, 70) : QColor(84, 100, 84));
	return canvas;
}

int ratingPreview(int argc, char **argv)
{
	const Layout layout = shippedLayout();
	RatingOptions o;
	o.language = argc > 3 ? QString::fromLatin1(argv[3]) : QStringLiteral("ru");
	o.columns = {"battles", "winrate", "damage"};
	const Translate tr = translation(o.language);

	Style style;
	style.font = QFont(QStringLiteral("Helvetica Neue"));
	style.font.setPixelSize(argc > 4 ? atoi(argv[4]) : 28);
	style.minWidth = argc > 5 ? atoi(argv[5]) : 0;
	for (const Column &c : layout.columns())
		style.ranges.insert(c.id, c.ranges);
	if (qEnvironmentVariableIsSet("BSS_RANGES"))
		style.rating.ranges = parseRanges(qEnvironmentVariable("BSS_RANGES"));
	if (qEnvironmentVariableIsSet("BSS_COLUMNS"))
		o.columns = qEnvironmentVariable("BSS_COLUMNS").split(',');

	struct Case {
		std::optional<double> rating, before;
		bool played;
		int calibration, battles;
	} cases[] = {{4512.4, 4425.0, true, 0, 7}, {5310.2, 5341.0, true, 0, 3}, {3240, 3265.0, true, 4, 6},
		     {{}, {}, true, 0, 2},         {3999.9, 3999.9, true, 0, 0}, {{}, {}, false, 0, 0}};
	Renderer renderer(QStringLiteral(BSS_SOURCE_DIR "/data/icons"));
	Emblems emblems({qEnvironmentVariable("BSS_LEAGUES")}, QStringLiteral(BSS_SOURCE_DIR "/data/icons"));
	QList<QImage> images;
	for (const auto look : {Renderer::RatingLook::Card, Renderer::RatingLook::Strip}) {
		for (const Case &c : cases) {
			RatingStanding s;
			s.known = true;
			s.season = 74;
			s.played = c.played;
			s.rating = c.rating;
			s.calibrationLeft = c.calibration;
			s.players = 63091;
			if (c.rating)
				s.place = 18250;
			RatingBattles battles;
			for (int i = 0; i < c.battles; ++i) {
				BattleRecord b;
				b.id = i + 1;
				b.season = 74;
				if (!i)
					b.ratingBefore = c.before;
				b.all = QJsonObject{{"battles", 1},
						    {"wins", i % 3 ? 1 : 0},
						    {"damage_dealt", 2100 + i * 137},
						    {"hits", 7},
						    {"shots", 9},
						    {"survived_battles", i % 2},
						    {"frags", i % 4}};
				battles.add(b);
			}
			RatingCard card = buildRatingCard(layout, s, battles, o, tr);
			if (look == Renderer::RatingLook::Card || qEnvironmentVariableIsSet("BSS_CAPTION"))
				card.nickname = "Streamer [CLAN]";
			Rendered r = renderer.render(card, look, style);
			std::printf("%s %dx%d\n", qPrintable(leagueName(card.league)), r.image.width(),
				    r.image.height());
			const auto emblem = emblems.get(card.league, qRound(r.emblem.width()), 1.0);
			QPainter p(&r.image);
			p.setRenderHint(QPainter::SmoothPixmapTransform);
			p.drawImage(r.emblem, emblem->atlas, QRectF(0, 0, emblem->frameSide, emblem->frameSide));
			p.end();
			images.append(r.image);
		}
	}
	// Two columns: the cards, then the strips.
	int wide[2] = {0, 0}, high[2] = {0, 0};
	for (qsizetype i = 0; i < images.size(); ++i) {
		wide[i / 6] = std::max(wide[i / 6], images[i].width());
		high[i / 6] += images[i].height() + 20;
	}
	QImage canvas = checkerboard(wide[0] * 2 + 80, high[0] / 2 + 60 + high[1] + 200);
	QPainter p(&canvas);
	int y[2] = {20, 20};
	for (qsizetype i = 0; i < 6; ++i) {
		p.drawImage(20 + static_cast<int>(i % 2) * (wide[0] + 20), y[i % 2], images[i]);
		y[i % 2] += images[i].height() + 20;
	}
	int below = std::max(y[0], y[1]);
	for (qsizetype i = 6; i < 12; ++i) {
		p.drawImage(20, below, images[i]);
		below += images[i].height() + 20;
	}
	p.end();
	return canvas.save(QString::fromLocal8Bit(argv[2])) ? 0 : 1;
}

} // namespace

int main(int argc, char **argv)
{
	qputenv("QT_QPA_PLATFORM", "offscreen");
	QGuiApplication app(argc, argv);
	if (argc < 3) {
		std::fprintf(stderr, "usage: render-preview <vehicles.json> <out.png> [lang] [px]\n");
		return 2;
	}
	if (QByteArray(argv[1]) == "rating")
		return ratingPreview(argc, argv);
	QFile f(QString::fromLocal8Bit(argv[1]));
	Catalog catalog;
	if (!f.open(QIODevice::ReadOnly) || !Catalog::parse(f.readAll(), catalog)) {
		std::fprintf(stderr, "cannot read the catalogue\n");
		return 1;
	}
	const Layout layout = shippedLayout();

	const struct {
		int tank;
		int wins, damage, hits, shots, survived, frags;
	} battles[] = {
		{3649, 1, 2140, 8, 10, 1, 2}, {3649, 0, 1310, 5, 9, 0, 1}, {3649, 1, 2890, 9, 11, 1, 3},
		{817, 1, 3120, 6, 8, 1, 2},   {817, 1, 2410, 5, 7, 0, 1},  {3937, 0, 1980, 4, 6, 0, 0},
		{2609, 1, 1250, 7, 12, 1, 2},
	};
	Session session;
	qint64 id = 1;
	// BSS_EMPTY: a session with no battles yet; BSS_NO_TOTAL: the total row off.
	for (const auto &b : battles) {
		if (qEnvironmentVariableIsSet("BSS_EMPTY"))
			break;
		BattleRecord r;
		r.id = id;
		r.tankId = b.tank;
		r.date = QDateTime(QDate(2026, 9, 29), QTime(18, 0)).addSecs(id * 420);
		r.all = QJsonObject{{"battles", 1},    {"wins", b.wins},   {"damage_dealt", b.damage},
				    {"hits", b.hits},  {"shots", b.shots}, {"survived_battles", b.survived},
				    {"frags", b.frags}};
		session.add(r);
		++id;
	}

	const QString lang = argc > 3 ? QString::fromLatin1(argv[3]) : QStringLiteral("ru");
	TableOptions o;
	o.language = lang;
	o.showTotal = !qEnvironmentVariableIsSet("BSS_NO_TOTAL");
	for (const Column &c : layout.columns())
		if (c.visibleByDefault)
			o.columns << c.id;
	Table table = buildTable(layout, session, catalog, o, translation(lang));

	table.caption = qEnvironmentVariable("BSS_CAPTION");
	Style style;
	style.font = QFont(QStringLiteral("Helvetica Neue"));
	style.font.setPixelSize(argc > 4 ? atoi(argv[4]) : 28);
	style.columnColors = {{"name", QColor(255, 255, 255)},
			      {"damage", QColor(255, 170, 60)},
			      {"winrate", QColor(110, 220, 120)},
			      {"tier", QColor(200, 206, 216)},
			      {"accuracy", QColor(120, 190, 255)}};
	style.labelsInside = argc > 5 && QByteArray(argv[5]) == "inside";
	if (argc > 6)
		style.minWidth = atoi(argv[6]);
	for (const Column &c : layout.columns())
		style.ranges.insert(c.id, c.ranges);
	// BSS_LOGO=<file> [BSS_LOGO_SIDE=left|right|top|bottom] [BSS_LOGO_ALIGN=start|center|end]
	style.logo.path = qEnvironmentVariable("BSS_LOGO");
	style.logo.show = !style.logo.path.isEmpty();
	const QString side = qEnvironmentVariable("BSS_LOGO_SIDE");
	style.logo.side = side == "right"    ? Logo::Side::Right
			  : side == "top"    ? Logo::Side::Top
			  : side == "bottom" ? Logo::Side::Bottom
					     : Logo::Side::Left;
	const QString align = qEnvironmentVariable("BSS_LOGO_ALIGN");
	style.logo.align = align == "start" ? Logo::Align::Start
			   : align == "end" ? Logo::Align::End
					    : Logo::Align::Center;
	Renderer renderer(QStringLiteral(BSS_SOURCE_DIR "/data/icons"));
	const QImage image = renderer.render(table, style).image;
	std::printf("image %dx%d\n", image.width(), image.height());

	// On a mid-grey checkerboard, the way OBS shows a transparent source.
	QImage canvas = checkerboard(image.width() + 80, image.height() + 80);
	QPainter p(&canvas);
	p.drawImage(40, 40, image);
	p.end();
	return canvas.save(QString::fromLocal8Bit(argv[2])) ? 0 : 1;
}
