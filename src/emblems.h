#pragma once

// The league emblems of the rating overlay. Animated ones are sprite sheets
// described by a leagues.json; a league without a sheet gets the plugin's own
// still picture, league-<name>.svg.

#include "core/rating.h"

#include <QHash>
#include <QImage>
#include <QString>
#include <QStringList>

#include <memory>

namespace bss {

// Every frame of one emblem at the size it is drawn in, in one image:
// premultiplied RGBA, left to right, top to bottom.
struct Emblem {
	QImage atlas;
	int frameSide = 0; // may be less than the size on screen: never enlarged here
	int columns = 1;
	int frames = 1;
	double fps = 0; // 0 for a still

	int frameAt(quint64 ns) const
	{
		return fps > 0 && frames > 1 ? static_cast<int>(static_cast<quint64>(ns / 1e9 * fps) % frames) : 0;
	}
};

class Emblems {
public:
	// `sheetDirs` may hold leagues.json and its sheets; the first that does
	// is used. `iconDir` holds the still pictures.
	Emblems(const QStringList &sheetDirs, QString iconDir);

	// `side`: the square's size on screen, in pixels.
	std::shared_ptr<const Emblem> get(League league, int side, double opacity);

private:
	struct Sheet {
		QString file;
		int side = 0, columns = 1, frames = 1;
		double fps = 0;
	};
	std::shared_ptr<const Emblem> build(League league, int side, double opacity);

	QString iconDir_;
	QHash<QString, Sheet> sheets_; // by league name
	// The last sheet read, so a change of size does not decode it again.
	QString decodedFile_;
	QImage decoded_;
	// Emblems some source still shows.
	QHash<QString, std::weak_ptr<const Emblem>> built_;
};

} // namespace bss
