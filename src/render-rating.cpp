// The rating overlay's two looks: a card for a corner of the screen and a
// strip for its edge. Every size follows the font's, so one setting scales
// the whole.

#include "render.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace bss {

namespace {

// A font `k` times the base size.
QFont scaled(const QFont &base, double k, bool bold)
{
	QFont f(base);
	f.setPixelSize(std::max(6, static_cast<int>(std::lround(base.pixelSize() * k))));
	if (bold) {
		// A style name chosen in the font dialog would win over the weight.
		f.setStyleName(QString());
		f.setBold(true);
	}
	return f;
}

double textWidth(const QFont &f, const QString &s)
{
	return s.isEmpty() ? 0.0 : std::ceil(QFontMetricsF(f).horizontalAdvance(s));
}

// Text on a baseline; returns where it ends.
double put(QPainter &p, double x, double baseline, const QFont &f, const QColor &c, const QString &s)
{
	p.setFont(f);
	p.setPen(c);
	p.drawText(QPointF(x, baseline), s);
	return x + textWidth(f, s);
}

// The baseline that centres a line of `f` in a box.
double centred(const QFont &f, double top, double height)
{
	const QFontMetricsF m(f);
	return top + (height + m.capHeight()) / 2;
}

QColor leagueColor(League league)
{
	switch (league) {
	case League::Silver:
		return QColor(196, 160, 110);
	case League::Gold:
		return QColor(240, 192, 64);
	case League::Platinum:
		return QColor(217, 207, 174);
	case League::Diamond:
		return QColor(190, 120, 255);
	case League::None:
		break;
	}
	return QColor(180, 190, 200);
}

void drawBlock(QPainter &p, const Style &style, const QSize &size)
{
	const int border = std::max(0, style.borderWidth);
	const double inset = border / 2.0;
	QPainterPath path;
	path.addRoundedRect(QRectF(inset, inset, size.width() - border, size.height() - border), style.radius,
			    style.radius);
	p.fillPath(path, style.block);
	if (border > 0 && style.border.alpha() > 0) {
		QPen pen(style.border);
		pen.setWidth(border);
		p.strokePath(path, pen);
	}
}

QImage canvas(double width, double height)
{
	QImage image(std::max(1, static_cast<int>(std::ceil(width))), std::max(1, static_cast<int>(std::ceil(height))),
		     QImage::Format_RGBA8888_Premultiplied);
	image.fill(Qt::transparent);
	return image;
}

void begin(QPainter &p, const Style &style)
{
	p.setRenderHint(QPainter::Antialiasing);
	p.setRenderHint(QPainter::TextAntialiasing);
	p.setOpacity(std::clamp(style.opacity, 0.0, 1.0));
}

QColor bandedColor(const QList<ValueRange> &ranges, const std::optional<double> &value, const QColor &otherwise)
{
	const QString banded = value ? rangeColor(ranges, *value) : QString();
	return banded.isEmpty() ? otherwise : QColor(banded);
}

QColor statColor(const RatingCard::Stat &s, const Style &style)
{
	return bandedColor(style.ranges.value(s.id), s.cell.value, style.columnColors.value(s.id, style.text));
}

QColor changeColor(const RatingCard &card, const RatingStyle &r, const QColor &same)
{
	return card.changeSign > 0 ? r.up : card.changeSign < 0 ? r.down : same;
}

} // namespace

Rendered Renderer::ratingCard(const RatingCard &card, const Style &style)
{
	const RatingStyle &r = style.rating;
	const double f = style.font.pixelSize();
	const QFont big = scaled(style.font, card.isNumber ? 2.2 : 1.55, true);
	const QFont change = scaled(style.font, 1.2, true);
	const QFont small = scaled(style.font, 0.8, false);
	const QFont statValue = scaled(style.font, 1.2, true);
	const QFont statLabel = scaled(style.font, 0.75, false);

	const int border = std::max(0, style.borderWidth);
	// A card wants more air than a table's row, in the same proportion.
	const double padX = 2 * std::max(0, style.paddingX) + border;
	const double padY = 3 * std::max(0, style.paddingY) + border;

	// The head: the emblem, and beside it the rating and the lines under it.
	// The emblem's square has room for its glow, so it may reach into the
	// padding.
	const double icon = r.icon ? std::round(5.2 * f) : 0;
	const double iconX = padX - 0.4 * f;
	const double textX = r.icon ? iconX + icon + 0.4 * f : padX;
	const double bigH = 2.4 * f, lineH = 1.05 * f, gap = 0.6 * f;
	const int lines = (card.nickname.isEmpty() ? 0 : 1) + (card.line.isEmpty() ? 0 : 1);
	const double textH = bigH + lines * lineH;
	const double headH = std::max(icon, textH);
	const double changeX = textX + textWidth(big, card.rating) + 0.45 * f;

	double height = 2 * padY + headH;
	if (card.progress)
		height += gap + 0.3 * f + 0.25 * f + lineH;
	// Up to four figures in a row; more go in rows of three.
	const int count = static_cast<int>(card.stats.size());
	const int perRow = count <= 4 ? std::max(1, count) : 3;
	const int rows = (count + perRow - 1) / perRow;
	const double statH = 1.4 * f + 0.95 * f;
	if (rows)
		height += gap + rows * statH + (rows - 1) * 0.4 * f;

	double right = changeX - 0.45 * f;
	if (!card.change.isEmpty())
		right = changeX + textWidth(change, card.change);
	right = std::max({right, textX + textWidth(small, card.nickname), textX + textWidth(small, card.line),
			  padX + textWidth(small, card.progressText)});
	QList<double> cells(perRow, 0.0);
	for (int i = 0; i < count; ++i)
		cells[i % perRow] = std::max({cells[i % perRow], textWidth(statValue, card.stats[i].cell.text),
					      textWidth(statLabel, card.stats[i].label)});
	double statsW = 0;
	for (double w : cells)
		statsW += w + (count ? 0.6 * f : 0);
	// Never narrower than a usual card, so it does not twitch with the numbers.
	const double content = std::max({right - padX, statsW, 18 * f, static_cast<double>(style.minWidth) - 2 * padX});

	Rendered out;
	out.image = canvas(content + 2 * padX, height);
	out.bodyWidth = out.image.width();
	QPainter p(&out.image);
	begin(p, style);
	drawBlock(p, style, out.image.size());

	if (r.icon)
		out.emblem = QRectF(iconX, padY + (headH - icon) / 2, icon, icon);
	double y = padY + (headH - textH) / 2;
	const double baseline = centred(big, y, bigH);
	put(p, textX, baseline, big, bandedColor(r.ranges, card.value, r.value), card.rating);
	put(p, changeX, baseline, change, changeColor(card, r, style.header), card.change);
	y += bigH;
	if (!card.nickname.isEmpty()) {
		put(p, textX, centred(small, y, lineH), small, r.nickname, card.nickname);
		y += lineH;
	}
	put(p, textX, centred(small, y, lineH), small, style.header, card.line);
	y = padY + headH;

	if (card.progress) {
		y += gap;
		const QRectF track(padX, y, content, 0.3 * f);
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(255, 255, 255, 46));
		p.drawRoundedRect(track, track.height() / 2, track.height() / 2);
		const double w = std::max(track.height(), track.width() * *card.progress);
		p.setBrush(leagueColor(card.league));
		p.drawRoundedRect(QRectF(track.x(), track.y(), w, track.height()), track.height() / 2,
				  track.height() / 2);
		y += 0.3 * f + 0.25 * f;
		put(p, padX, centred(small, y, lineH), small, style.header, card.progressText);
		y += lineH;
	}

	if (rows) {
		y += gap;
		const double spare = (content - (statsW - 0.6 * f * perRow)) / perRow;
		for (int i = 0; i < count; ++i) {
			const int column = i % perRow;
			if (i && !column)
				y += statH + 0.4 * f;
			double x = padX;
			for (int c = 0; c < column; ++c)
				x += cells[c] + spare;
			const double middle = x + (cells[column] + spare) / 2;
			const RatingCard::Stat &s = card.stats[i];
			put(p, middle - textWidth(statValue, s.cell.text) / 2, centred(statValue, y, 1.4 * f),
			    statValue, statColor(s, style), s.cell.text);
			put(p, middle - textWidth(statLabel, s.label) / 2, centred(statLabel, y + 1.4 * f, 0.95 * f),
			    statLabel, style.header, s.label);
		}
	}
	p.end();
	return out;
}

Rendered Renderer::ratingStrip(const RatingCard &card, const Style &style)
{
	const RatingStyle &r = style.rating;
	const double f = style.font.pixelSize();
	const QFont big = scaled(style.font, card.isNumber ? 1.4 : 1.2, true);
	const QFont bold = scaled(style.font, 1.0, true);
	const QFont label = scaled(style.font, 0.8, false);
	const QFont &value = style.font;

	// One piece of text after another; those that belong together stand close.
	struct Piece {
		QFont font;
		QColor color;
		QString text;
		bool joined; // to the one before
	};
	QList<Piece> pieces;
	auto add = [&](const QFont &font, const QColor &color, const QString &text, bool joined = false) {
		if (!text.isEmpty())
			pieces.append({font, color, text, joined});
	};
	add(bold, r.nickname, card.nickname);
	add(big, bandedColor(r.ranges, card.value, r.value), card.rating);
	add(bold, changeColor(card, r, style.header), card.change, true);
	add(label, style.header, card.factLabel);
	add(value, style.text, card.fact, true);
	for (const RatingCard::Stat &s : card.stats) {
		add(label, style.header, s.label);
		add(value, statColor(s, style), s.cell.text, !s.label.isEmpty());
	}

	const int border = std::max(0, style.borderWidth);
	const double padX = 2 * std::max(0, style.paddingX) + border;
	const double padY = std::max(0, style.paddingY) + border;
	const double icon = r.icon ? std::round(3 * f) : 0;
	const double start = r.icon ? border + 0.2 * f + icon + 0.5 * f : padX;
	const double joinedGap = 0.35 * f;
	double wideGap = 1.1 * f;

	double width = start + padX;
	int gaps = 0;
	for (qsizetype i = 0; i < pieces.size(); ++i) {
		width += textWidth(pieces[i].font, pieces[i].text);
		if (!i)
			continue;
		width += pieces[i].joined ? joinedGap : wideGap;
		gaps += pieces[i].joined ? 0 : 1;
	}
	// A width the streamer set is shared between the gaps.
	if (style.minWidth > width) {
		if (gaps)
			wideGap += (style.minWidth - width) / gaps;
		width = style.minWidth;
	}
	const double height = std::max(icon + 2 * border + 0.2 * f, 1.5 * f + 2 * padY);

	Rendered out;
	out.image = canvas(width, height);
	out.bodyWidth = out.image.width();
	QPainter p(&out.image);
	begin(p, style);
	drawBlock(p, style, out.image.size());
	if (r.icon)
		out.emblem = QRectF(border + 0.2 * f, (height - icon) / 2, icon, icon);
	// One baseline, at which the rating stands in the middle.
	const double baseline = centred(big, 0, height);
	double x = start;
	for (qsizetype i = 0; i < pieces.size(); ++i) {
		if (i)
			x += pieces[i].joined ? joinedGap : wideGap;
		x = put(p, x, baseline, pieces[i].font, pieces[i].color, pieces[i].text);
	}
	p.end();
	return out;
}

} // namespace bss
