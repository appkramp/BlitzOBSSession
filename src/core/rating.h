#pragma once

// Rating battles: where the player stands, the battles of the period, and
// what the rating overlay shows of them. The counterpart of session.h and
// table.h for the server's "rating" mode. The renderer only paints this.

#include "layout.h"
#include "session.h"
#include "table.h"

#include <QDateTime>
#include <QMap>
#include <QString>
#include <QStringList>

#include <optional>

namespace bss {

// The server's `rating` message.
struct RatingStanding {
	bool known = false;           // a message has arrived
	int season = 0;               // the realm's current one; 0 when not known
	bool played = false;          // a battle this season
	std::optional<double> rating; // absent below 3000, where the game hides it
	int calibrationLeft = 0;
	std::optional<int> place;
	int players = 0;

	bool operator==(const RatingStanding &o) const
	{
		return known == o.known && season == o.season && played == o.played && rating == o.rating &&
		       calibrationLeft == o.calibrationLeft && place == o.place && players == o.players;
	}
};

// None: no battle this season, or nothing known yet. Silver is a player whose
// rating is hidden, below 3000.
enum class League { None, Silver, Gold, Platinum, Diamond };

League leagueOf(const RatingStanding &standing);
// "none", "silver", "gold", "platinum", "diamond" — as the pictures are named.
QString leagueName(League league);

// The rating battles received, of whatever season: the period may span two,
// and the current one can change while the plugin runs.
class RatingBattles {
public:
	bool add(const BattleRecord &record);
	void clear() { records_.clear(); }
	bool isEmpty() const { return records_.isEmpty(); }
	// The resume cursor. Not comparable with a regular battle's id.
	qint64 lastId() const { return records_.isEmpty() ? 0 : records_.lastKey(); }

	struct Summary {
		Counters totals;
		// The rating before the first battle; absent when it was hidden, or
		// when a record mixes two seasons.
		std::optional<double> start;
		QDateTime lastBattle;
	};
	Summary summary(int season) const;

private:
	QMap<qint64, BattleRecord> records_;
};

struct RatingOptions {
	QStringList columns; // ids of the layout's value columns, in display order
	bool showPlace = true;
	bool showProgress = true;
	QString language = QStringLiteral("en");
};

struct RatingCard {
	League league = League::None;
	QString nickname;
	QString rating; // "4512", "below 3000", "No rating", a dash
	// The number as shown, for colours that depend on it; 0 for a hidden
	// rating, which is below every threshold; absent when there is none.
	std::optional<double> value;
	bool isNumber = false;
	QString change; // "+87", "−25", "0"; empty when not known
	int changeSign = 0;
	QString line;                   // the card: "Place 18,250 of 63,091", calibration, the season
	QString factLabel;              // the strip: "Place"
	QString fact;                   //            "18,250"
	std::optional<double> progress; // 0–1 through the league
	QString progressText;           // "488 to the Diamond league"

	struct Stat {
		QString id;
		QString label;
		Cell cell;
	};
	QList<Stat> stats;
};

RatingCard buildRatingCard(const Layout &layout, const RatingStanding &standing, const RatingBattles &battles,
			   const RatingOptions &options, const Translate &tr);

} // namespace bss
