#include "rating.h"

#include <algorithm>
#include <cmath>

namespace bss {

namespace {

constexpr double kGold = 3000, kPlatinum = 4000, kDiamond = 5000;

QString grouped(int value, const QLocale &locale)
{
	return locale.toString(value);
}

} // namespace

League leagueOf(const RatingStanding &s)
{
	if (!s.known || !s.played)
		return League::None;
	if (!s.rating)
		return League::Silver;
	// The application compares the rating as the game writes it, to a tenth:
	// 3999.9 is still Gold, though it is shown as 4000.
	const double r = std::round(*s.rating * 10) / 10;
	return r >= kDiamond    ? League::Diamond
	       : r >= kPlatinum ? League::Platinum
	       : r >= kGold     ? League::Gold
				: League::Silver;
}

QString leagueName(League league)
{
	switch (league) {
	case League::Silver:
		return QStringLiteral("silver");
	case League::Gold:
		return QStringLiteral("gold");
	case League::Platinum:
		return QStringLiteral("platinum");
	case League::Diamond:
		return QStringLiteral("diamond");
	case League::None:
		break;
	}
	return QStringLiteral("none");
}

bool RatingBattles::add(const BattleRecord &record)
{
	if (records_.contains(record.id))
		return false;
	records_.insert(record.id, record);
	return true;
}

// As the server's own summary (the Telegram bot's /rating) counts it: a record
// that may belong to two seasons counts, but leaves the change unknown.
RatingBattles::Summary RatingBattles::summary(int season) const
{
	Summary s;
	bool started = false, mixed = false;
	for (const BattleRecord &r : records_) {
		if (r.season == 0)
			mixed = true;
		else if (r.season != season)
			continue;
		else if (!started) {
			s.start = r.ratingBefore;
			started = true;
		}
		s.totals.add(r.all);
		if (r.date.isValid() && (!s.lastBattle.isValid() || r.date > s.lastBattle))
			s.lastBattle = r.date;
	}
	if (mixed)
		s.start.reset();
	return s;
}

RatingCard buildRatingCard(const Layout &layout, const RatingStanding &standing, const RatingBattles &battles,
			   const RatingOptions &options, const Translate &tr)
{
	const QLocale locale = overlayLocale(options.language);
	const RatingBattles::Summary period = battles.summary(standing.season);

	RatingCard card;
	card.league = leagueOf(standing);
	if (!standing.known) {
		card.rating = QStringLiteral("—");
	} else if (!standing.played) {
		card.rating = tr(QStringLiteral("Overlay.Rating.None"));
		if (standing.season > 0)
			card.line = tr(QStringLiteral("Overlay.Rating.Season")).arg(standing.season);
	} else if (!standing.rating) {
		card.rating = tr(QStringLiteral("Overlay.Rating.Hidden"));
		card.value = 0;
		card.line = tr(QStringLiteral("Overlay.Rating.NoPlace"));
	} else {
		const double shown = std::round(*standing.rating);
		card.rating = QString::number(shown, 'f', 0);
		card.value = shown;
		card.isNumber = true;
		if (period.start) {
			// Of the numbers as they are shown, so they add up on screen.
			const int change = static_cast<int>(shown - std::round(*period.start));
			card.changeSign = change > 0 ? 1 : change < 0 ? -1 : 0;
			card.change = change > 0   ? QStringLiteral("+%1").arg(change)
				      : change < 0 ? QStringLiteral("−%1").arg(-change)
						   : QStringLiteral("0");
		}
		if (standing.place) {
			card.factLabel = tr(QStringLiteral("Overlay.Rating.PlaceShort"));
			card.fact = grouped(*standing.place, locale);
			card.line = tr(QStringLiteral("Overlay.Rating.Place"))
					    .arg(card.fact, grouped(standing.players, locale));
		}
	}
	if (standing.known && standing.played && standing.calibrationLeft > 0) {
		card.line = tr(QStringLiteral("Overlay.Rating.Calibration")).arg(standing.calibrationLeft);
		card.factLabel = tr(QStringLiteral("Overlay.Rating.CalibrationShort"));
		card.fact = QString::number(standing.calibrationLeft);
	}
	if (!options.showPlace) {
		card.line.clear();
		card.factLabel.clear();
		card.fact.clear();
	}

	if (options.showProgress && card.isNumber && (card.league == League::Gold || card.league == League::Platinum)) {
		const bool gold = card.league == League::Gold;
		const double from = gold ? kGold : kPlatinum, to = gold ? kPlatinum : kDiamond;
		card.progress = std::clamp((*standing.rating - from) / (to - from), 0.0, 1.0);
		card.progressText = tr(gold ? QStringLiteral("Overlay.Rating.ToPlatinum")
					    : QStringLiteral("Overlay.Rating.ToDiamond"))
					    .arg(static_cast<int>(std::ceil(to - *standing.rating)));
	}

	for (const QString &id : options.columns)
		for (const Column &c : layout.columns())
			if (c.id == id && c.kind == Column::Kind::Value)
				card.stats.append({c.id, c.header.isEmpty() ? QString() : tr(c.header),
						   valueCell(c, period.totals, locale)});
	return card;
}

} // namespace bss
