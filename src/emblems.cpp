#include "emblems.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSvgRenderer>

#include <algorithm>

namespace bss {

Emblems::Emblems(const QStringList &sheetDirs, QString iconDir) : iconDir_(std::move(iconDir))
{
	for (const QString &path : sheetDirs) {
		const QDir dir(path);
		QFile f(dir.filePath(QStringLiteral("leagues.json")));
		if (path.isEmpty() || !f.open(QIODevice::ReadOnly))
			continue;
		const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
		for (const QJsonValue v : root.value(QStringLiteral("leagues")).toArray()) {
			const QJsonObject o = v.toObject();
			Sheet s;
			// Only a file of that directory, whatever the description says.
			s.file = dir.filePath(QFileInfo(o.value(QStringLiteral("file")).toString()).fileName());
			s.side = o.value(QStringLiteral("frameWidth")).toInt();
			s.columns = o.value(QStringLiteral("columns")).toInt();
			s.frames = o.value(QStringLiteral("frameCount")).toInt();
			s.fps = o.value(QStringLiteral("fps")).toDouble();
			const bool square = s.side == o.value(QStringLiteral("frameHeight")).toInt();
			if (square && s.side > 0 && s.side <= 1024 && s.columns > 0 && s.frames > 0 &&
			    s.frames <= 1000 && s.fps > 0 && s.fps <= 120 && QFileInfo(s.file).isFile())
				sheets_.insert(o.value(QStringLiteral("league")).toString(), s);
		}
		if (!sheets_.isEmpty())
			break;
	}
}

std::shared_ptr<const Emblem> Emblems::get(League league, int side, double opacity)
{
	side = std::max(1, side);
	const QString key =
		QStringLiteral("%1|%2|%3").arg(leagueName(league)).arg(side).arg(std::lround(opacity * 100));
	if (auto held = built_.value(key).lock())
		return held;
	auto emblem = build(league, side, std::clamp(opacity, 0.0, 1.0));
	built_.removeIf([](const auto &it) { return it.value().expired(); });
	built_.insert(key, emblem);
	return emblem;
}

std::shared_ptr<const Emblem> Emblems::build(League league, int side, double opacity)
{
	auto e = std::make_shared<Emblem>();
	const QString name = leagueName(league);

	if (const auto it = sheets_.constFind(name); it != sheets_.constEnd()) {
		const Sheet &s = it.value();
		if (decodedFile_ != s.file) {
			decoded_ = QImage(s.file).convertToFormat(QImage::Format_ARGB32_Premultiplied);
			decodedFile_ = s.file;
		}
		const int rows = (s.frames + s.columns - 1) / s.columns;
		if (decoded_.width() >= s.columns * s.side && decoded_.height() >= rows * s.side) {
			e->frameSide = std::min(side, s.side);
			e->columns = s.columns;
			e->frames = s.frames;
			e->fps = s.fps;
			e->atlas = QImage(s.columns * e->frameSide, rows * e->frameSide,
					  QImage::Format_RGBA8888_Premultiplied);
			e->atlas.fill(Qt::transparent);
			QPainter p(&e->atlas);
			p.setOpacity(opacity);
			for (int i = 0; i < s.frames; ++i) {
				const QPoint at(i % s.columns, i / s.columns);
				// Frame by frame, so neighbours do not bleed into each other.
				QImage frame = decoded_.copy(QRect(at * s.side, QSize(s.side, s.side)));
				if (e->frameSide != s.side)
					frame = frame.scaled(e->frameSide, e->frameSide, Qt::IgnoreAspectRatio,
							     Qt::SmoothTransformation);
				p.drawImage(at * e->frameSide, frame);
			}
			return e;
		}
	}

	e->frameSide = side;
	e->atlas = QImage(side, side, QImage::Format_RGBA8888_Premultiplied);
	e->atlas.fill(Qt::transparent);
	QSvgRenderer svg(QDir(iconDir_).filePath(QStringLiteral("league-%1.svg").arg(name)));
	if (svg.isValid()) {
		QPainter p(&e->atlas);
		p.setRenderHint(QPainter::Antialiasing);
		p.setOpacity(opacity);
		svg.render(&p, QRectF(0, 0, side, side));
	}
	return e;
}

} // namespace bss
