// The "Blitz Session Stats" source: a texture painted on the Qt main thread
// from the shared session, uploaded on the graphics thread.
//
// OBS calls a source from several threads: update and properties from the UI,
// render on the graphics thread, destroy from wherever the last reference is
// dropped. The source's data therefore lives in a shared_ptr; the main thread
// reaches it through a weak_ptr, and everything the threads share is behind
// the source's mutex.

#include "plugin.h"

#include "catalog-store.h"
#include "core/rating.h"
#include "core/table.h"
#include "emblems.h"
#include "render.h"
#include "stats-client.h"
#include "ui/columns-dialog.h"
#include "ui/ranges-dialog.h"

#include <obs-module.h>
#include <plugin-support.h>

#include <QApplication>
#include <QGuiApplication>
#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QImage>

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <vector>

namespace bss {

namespace {

constexpr const char *kSourceId = "blitz_session_stats";
// A copy: another account, drawn the way a main source is set up.
constexpr const char *kCopySourceId = "blitz_session_stats_account";
constexpr const char *kAccountId = "account_id";
constexpr const char *kAccountRealm = "account_realm";
constexpr const char *kStyleFrom = "style_from";
constexpr const char *kShowNickname = "show_nickname";
constexpr const char *kColorNickname = "color_nickname";
constexpr const char *kNicknameFont = "nickname_font";
constexpr const char *kLogoShow = "logo_show";
constexpr const char *kLogoPath = "logo_path";
constexpr const char *kLogoSide = "logo_side";
constexpr const char *kLogoAlign = "logo_align";
constexpr const char *kLogoMode = "logo_mode";
constexpr const char *kLogoWidth = "logo_width";
constexpr const char *kLogoHeight = "logo_height";
constexpr const char *kLogoGap = "logo_gap";
constexpr const char *kLogoOpacity = "logo_opacity";

constexpr const char *kRows = "rows";
constexpr const char *kSortBy = "sort_by";
constexpr const char *kSortDir = "sort_dir";
constexpr const char *kColumnOrder = "column_order";
constexpr const char *kMaxRows = "max_rows";
constexpr const char *kWidth = "width";
constexpr const char *kShowHeader = "show_header";
constexpr const char *kHeaderPlace = "header_place";
constexpr const char *kShowTotal = "show_total";
constexpr const char *kFont = "font";
constexpr const char *kColorHeader = "color_header";
constexpr const char *kColorTotal = "color_total";
constexpr const char *kBlockColor = "block_color";
constexpr const char *kBlockOpacity = "block_opacity";
constexpr const char *kBorderColor = "border_color";
constexpr const char *kBorderWidth = "border_width";
constexpr const char *kCornerRadius = "corner_radius";
constexpr const char *kOpacity = "opacity";
constexpr const char *kPaddingX = "padding_x";
constexpr const char *kPaddingY = "padding_y";
constexpr const char *kColumnSpacing = "column_spacing";
constexpr const char *kRowSpacing = "row_spacing";
constexpr const char *kTanksGroup = "tanks";

// Which battles a source shows, and how the rating ones are drawn.
constexpr const char *kStats = "stats";
constexpr const char *kRatingLook = "rating_look";
constexpr const char *kRatingIcon = "rating_icon";
constexpr const char *kRatingPlace = "rating_place";
constexpr const char *kRatingProgress = "rating_progress";
constexpr const char *kRatingColumns = "rating_columns";
constexpr const char *kCardWidth = "card_width";
constexpr const char *kStripWidth = "strip_width";
constexpr const char *kStripNickname = "strip_nickname";
constexpr const char *kColorRating = "color_rating";
constexpr const char *kColorUp = "color_rating_up";
constexpr const char *kColorDown = "color_rating_down";
constexpr const char *kColorRatingNickname = "color_rating_nickname";
// Which part of the properties is open; of no meaning to the overlay.
constexpr const char *kSection = "ui_section";
// The rating among the columns whose colour depends on the value.
constexpr const char *kRatingRangesId = "rating";

QByteArray columnKey(const QString &id)
{
	return QByteArrayLiteral("col_") + id.toUtf8();
}

QByteArray colorKey(const QString &id)
{
	return QByteArrayLiteral("color_col_") + id.toUtf8();
}

// The colour a column's data starts with: the tier a little dimmer than the
// rest, so the name and the numbers stand out.
QColor defaultColumnColor(const Column &c)
{
	return c.kind == Column::Kind::Tier ? QColor(200, 206, 216) : QColor(255, 255, 255);
}

QByteArray rangesKey(const QString &id)
{
	return QByteArrayLiteral("ranges_") + id.toUtf8();
}

// A column's colour bands: the source's own once it has saved any (an empty
// string meaning none), otherwise the template's.
QList<ValueRange> columnRanges(const Column &c, obs_data_t *settings)
{
	const QByteArray key = rangesKey(c.id);
	if (obs_data_has_user_value(settings, key.constData()))
		return parseRanges(QString::fromUtf8(obs_data_get_string(settings, key.constData())));
	return c.ranges;
}

QByteArray tankKey(int tankId)
{
	return QByteArrayLiteral("tank_") + QByteArray::number(tankId);
}

// The rating's figures, in the order they are shown.
QStringList ratingColumns(obs_data_t *settings)
{
	return QString::fromUtf8(obs_data_get_string(settings, kRatingColumns))
		.split(QLatin1Char(','), Qt::SkipEmptyParts);
}

// OBS colours are 0xAABBGGRR.
QColor toColor(long long abgr)
{
	const auto v = static_cast<quint32>(abgr);
	return QColor(static_cast<int>(v & 0xFF), static_cast<int>((v >> 8) & 0xFF), static_cast<int>((v >> 16) & 0xFF),
		      static_cast<int>((v >> 24) & 0xFF));
}

long long fromColor(const QColor &c)
{
	return static_cast<long long>(static_cast<quint32>(c.red()) | static_cast<quint32>(c.green()) << 8 |
				      static_cast<quint32>(c.blue()) << 16 | static_cast<quint32>(c.alpha()) << 24);
}

QString columnLabel(const Column &c)
{
	return c.label.isEmpty() ? c.id : uiText(c.label.toUtf8().constData());
}

// Every column id, in the order this source shows them.
QStringList columnOrder(const Layout &layout, obs_data_t *settings)
{
	const QString saved = QString::fromUtf8(obs_data_get_string(settings, kColumnOrder));
	return orderedColumnIds(layout, saved.split(QLatin1Char(','), Qt::SkipEmptyParts));
}

const char *defaultFontFace()
{
#if defined(_WIN32)
	return "Segoe UI";
#elif defined(__APPLE__)
	return "Helvetica Neue";
#else
	return "Sans Serif";
#endif
}

// An OBS font property: face, style, pixel size and the bold / italic /
// underline / strikeout flags.
QFont readFont(obs_data_t *settings, const char *key)
{
	obs_data_t *data = obs_data_get_obj(settings, key);
	QFont font(QString::fromUtf8(obs_data_get_string(data, "face")));
	font.setStyleName(QString::fromUtf8(obs_data_get_string(data, "style")));
	font.setPixelSize(std::max(6, static_cast<int>(obs_data_get_int(data, "size"))));
	const long long flags = obs_data_get_int(data, "flags");
	font.setBold(flags & OBS_FONT_BOLD);
	font.setItalic(flags & OBS_FONT_ITALIC);
	font.setUnderline(flags & OBS_FONT_UNDERLINE);
	font.setStrikeOut(flags & OBS_FONT_STRIKEOUT);
	obs_data_release(data);
	return font;
}

void setDefaultFont(obs_data_t *settings, const char *key, int size, long long flags)
{
	obs_data_t *font = obs_data_create();
	obs_data_set_default_string(font, "face", defaultFontFace());
	obs_data_set_default_string(font, "style", flags & OBS_FONT_BOLD ? "Bold" : "Regular");
	obs_data_set_default_int(font, "size", size);
	obs_data_set_default_int(font, "flags", flags);
	obs_data_set_default_obj(settings, key, font);
	obs_data_release(font);
}

// The nickname's settings, the same on a main source and on a copy.
void nicknameDefaults(obs_data_t *settings)
{
	obs_data_set_default_bool(settings, kShowNickname, true);
	setDefaultFont(settings, kNicknameFont, 28, OBS_FONT_BOLD);
	obs_data_set_default_int(settings, kColorNickname, fromColor(QColor(255, 255, 255)));
}

void addNickname(obs_properties_t *props)
{
	obs_properties_add_bool(props, kShowNickname, obs_module_text("Prop.ShowNickname"));
	obs_properties_add_font(props, kNicknameFont, obs_module_text("Prop.NicknameFont"));
	obs_properties_add_color_alpha(props, kColorNickname, obs_module_text("Prop.ColorNickname"));
}

// The logo's settings, the same on a main source and on a copy.
void logoDefaults(obs_data_t *settings)
{
	const Logo l;
	obs_data_set_default_bool(settings, kLogoShow, false);
	obs_data_set_default_string(settings, kLogoPath, "");
	obs_data_set_default_string(settings, kLogoSide, "left");
	obs_data_set_default_string(settings, kLogoAlign, "center");
	obs_data_set_default_string(settings, kLogoMode, "fit");
	obs_data_set_default_int(settings, kLogoWidth, l.width);
	obs_data_set_default_int(settings, kLogoHeight, l.height);
	obs_data_set_default_int(settings, kLogoGap, l.gap);
	obs_data_set_default_int(settings, kLogoOpacity, 100);
}

Logo readLogo(obs_data_t *settings)
{
	Logo l;
	l.show = obs_data_get_bool(settings, kLogoShow);
	l.path = QString::fromUtf8(obs_data_get_string(settings, kLogoPath));
	const QString side = QString::fromUtf8(obs_data_get_string(settings, kLogoSide));
	l.side = side == QLatin1String("right")    ? Logo::Side::Right
		 : side == QLatin1String("top")    ? Logo::Side::Top
		 : side == QLatin1String("bottom") ? Logo::Side::Bottom
						   : Logo::Side::Left;
	const QString align = QString::fromUtf8(obs_data_get_string(settings, kLogoAlign));
	l.align = align == QLatin1String("start") ? Logo::Align::Start
		  : align == QLatin1String("end") ? Logo::Align::End
						  : Logo::Align::Center;
	const QString mode = QString::fromUtf8(obs_data_get_string(settings, kLogoMode));
	l.mode = mode == QLatin1String("stretch")    ? Logo::Mode::Stretch
		 : mode == QLatin1String("original") ? Logo::Mode::Original
						     : Logo::Mode::Fit;
	l.width = static_cast<int>(obs_data_get_int(settings, kLogoWidth));
	l.height = static_cast<int>(obs_data_get_int(settings, kLogoHeight));
	l.gap = static_cast<int>(obs_data_get_int(settings, kLogoGap));
	l.opacity = static_cast<double>(obs_data_get_int(settings, kLogoOpacity)) / 100.0;
	return l;
}

// `open`: whether the logo's settings are on screen at all.
void showLogoSettings(obs_properties_t *props, obs_data_t *settings, bool open)
{
	const bool show = open && obs_data_get_bool(settings, kLogoShow);
	obs_property_set_visible(obs_properties_get(props, kLogoShow), open);
	const bool sized = QString::fromUtf8(obs_data_get_string(settings, kLogoMode)) != QLatin1String("original");
	for (const char *key : {kLogoPath, kLogoSide, kLogoAlign, kLogoMode, kLogoGap, kLogoOpacity})
		obs_property_set_visible(obs_properties_get(props, key), show);
	obs_property_set_visible(obs_properties_get(props, kLogoWidth), show && sized);
	obs_property_set_visible(obs_properties_get(props, kLogoHeight), show && sized);
}

bool logoModified(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	// A copy has no sections: there the logo's settings are always open.
	showLogoSettings(props, settings,
			 !obs_properties_get(props, kSection) ||
				 std::strcmp(obs_data_get_string(settings, kSection), "logo") == 0);
	return true;
}

void addLogo(obs_properties_t *g)
{
	obs_property_t *show = obs_properties_add_bool(g, kLogoShow, obs_module_text("Logo.Show"));
	obs_property_set_modified_callback(show, logoModified);
	obs_properties_add_path(g, kLogoPath, obs_module_text("Logo.File"), OBS_PATH_FILE,
				"Images (*.png *.jpg *.jpeg *.gif *.bmp *.webp *.svg);;All files (*.*)", nullptr);

	obs_property_t *side = obs_properties_add_list(g, kLogoSide, obs_module_text("Logo.Side"), OBS_COMBO_TYPE_LIST,
						       OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(side, obs_module_text("Logo.Side.Left"), "left");
	obs_property_list_add_string(side, obs_module_text("Logo.Side.Right"), "right");
	obs_property_list_add_string(side, obs_module_text("Logo.Side.Top"), "top");
	obs_property_list_add_string(side, obs_module_text("Logo.Side.Bottom"), "bottom");
	obs_property_t *align = obs_properties_add_list(g, kLogoAlign, obs_module_text("Logo.Align"),
							OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(align, obs_module_text("Logo.Align.Start"), "start");
	obs_property_list_add_string(align, obs_module_text("Logo.Align.Center"), "center");
	obs_property_list_add_string(align, obs_module_text("Logo.Align.End"), "end");

	obs_property_t *mode = obs_properties_add_list(g, kLogoMode, obs_module_text("Logo.Mode"), OBS_COMBO_TYPE_LIST,
						       OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(mode, obs_module_text("Logo.Mode.Fit"), "fit");
	obs_property_list_add_string(mode, obs_module_text("Logo.Mode.Stretch"), "stretch");
	obs_property_list_add_string(mode, obs_module_text("Logo.Mode.Original"), "original");
	obs_property_set_modified_callback(mode, logoModified);
	obs_property_t *w = obs_properties_add_int(g, kLogoWidth, obs_module_text("Logo.Width"), 8, 4000, 1);
	obs_property_int_set_suffix(w, " px");
	obs_property_t *h = obs_properties_add_int(g, kLogoHeight, obs_module_text("Logo.Height"), 8, 4000, 1);
	obs_property_int_set_suffix(h, " px");
	obs_property_t *gap = obs_properties_add_int(g, kLogoGap, obs_module_text("Logo.Gap"), 0, 500, 1);
	obs_property_int_set_suffix(gap, " px");
	obs_properties_add_int_slider(g, kLogoOpacity, obs_module_text("Logo.Opacity"), 0, 100, 1);
}

enum class Stats { Regular, Rating, Auto };

Stats readStats(obs_data_t *settings)
{
	const QString stats = QString::fromUtf8(obs_data_get_string(settings, kStats));
	return stats == QLatin1String("rating") ? Stats::Rating
	       : stats == QLatin1String("auto") ? Stats::Auto
						: Stats::Regular;
}

Renderer::RatingLook readRatingLook(obs_data_t *settings)
{
	return QString::fromUtf8(obs_data_get_string(settings, kRatingLook)) == QLatin1String("strip")
		       ? Renderer::RatingLook::Strip
		       : Renderer::RatingLook::Card;
}

// All a main source is set up with, and its copies take from it.
struct Look {
	Stats stats = Stats::Regular;
	TableOptions table;
	Renderer::RatingLook ratingLook = Renderer::RatingLook::Card;
	RatingOptions rating;
	int ratingWidth = 0; // the least one, of that look
	bool stripNickname = false;
	Style style;
};

struct OverlaySource {
	obs_source_t *source = nullptr;
	bool isCopy = false;

	std::mutex mu;
	Look look;
	// The nickname: each source's own, a copy's too. The font and the colour
	// are the table's; the rating looks have their own.
	struct {
		bool show = true;
		QFont font;
		QColor color;
	} nickname;
	Logo logo;          // each source's own, a copy's too
	AccountRef account; // a copy's account; the key's own for a main source
	QString styleFrom;  // a copy: the uuid of the main source it looks like; empty for the first
	Rendered pending;
	std::shared_ptr<const Emblem> pendingEmblem;
	bool hasPending = false;

	// Graphics thread only.
	gs_texture_t *texture = nullptr;
	gs_texture_t *emblemTexture = nullptr;
	std::shared_ptr<const Emblem> emblem; // what emblemTexture holds
	QRectF emblemRect;

	std::atomic<uint32_t> cx{0}, cy{0};
	std::atomic<uint32_t> bodyCx{0};            // without the logo
	std::atomic<const char *> widthKey{kWidth}; // the setting its width is kept in now
};

std::mutex g_registryMu;
std::vector<std::weak_ptr<OverlaySource>> g_registry;

std::vector<std::shared_ptr<OverlaySource>> allSources()
{
	std::vector<std::shared_ptr<OverlaySource>> sources;
	std::lock_guard<std::mutex> lock(g_registryMu);
	for (const auto &w : g_registry)
		if (auto s = w.lock())
			sources.push_back(std::move(s));
	return sources;
}

// The main source a copy takes its look from: the one it names, or the
// first there is.
std::shared_ptr<OverlaySource> mainFor(const QString &uuid)
{
	std::shared_ptr<OverlaySource> first;
	for (const auto &s : allSources()) {
		if (s->isCopy)
			continue;
		if (!uuid.isEmpty() && QString::fromUtf8(obs_source_get_uuid(s->source)) == uuid)
			return s;
		if (!first)
			first = s;
	}
	return first;
}

QString nicknameCaption(const QString &nickname, const QString &clanTag)
{
	return clanTag.isEmpty() ? nickname : QStringLiteral("%1 [%2]").arg(nickname, clanTag);
}

void renderSource(OverlaySource &s)
{
	Plugin *p = plugin();
	if (!p || !p->renderer)
		return;

	Look look;
	bool showNickname = true;
	QFont nicknameFont;
	QColor nicknameColor;
	Logo logo;
	AccountRef account;
	QString styleFrom;
	{
		std::lock_guard<std::mutex> lock(s.mu);
		look = s.look;
		showNickname = s.nickname.show;
		nicknameFont = s.nickname.font;
		nicknameColor = s.nickname.color;
		logo = s.logo;
		account = s.account;
		styleFrom = s.styleFrom;
	}
	if (s.isCopy) {
		// Everything about the look is the main source's, but the nickname.
		const auto main = mainFor(styleFrom);
		if (!main)
			return;
		std::lock_guard<std::mutex> lock(main->mu);
		look = main->look;
	}
	Style &style = look.style;
	style.captionFont = nicknameFont;
	style.caption = nicknameColor;
	style.logo = logo;

	const Feed *regular = p->client->feed(account);
	AccountRef ratingRef = account;
	ratingRef.rating = true;
	const Feed *rated = look.stats == Stats::Regular ? nullptr : p->client->feed(ratingRef);

	bool rating = look.stats == Stats::Rating;
	if (look.stats == Stats::Auto && rated) {
		// The battles last fought; the regular ones until there is any.
		const QDateTime last = rated->ratingBattles.summary(rated->standing.season).lastBattle;
		rating = last.isValid() &&
			 (!regular || !regular->session.lastBattle().isValid() || last > regular->session.lastBattle());
	}

	QString nickname;
	const Feed *feed = rating ? rated : regular;
	if (feed && !feed->nickname.isEmpty())
		nickname = nicknameCaption(feed->nickname, feed->clanTag);
	else if (account.isOwn())
		nickname = nicknameCaption(p->client->account().nickname, p->client->account().clanTag);
	else
		nickname = QStringLiteral("#%1").arg(account.id);

	const auto translate = [](const QString &key) {
		return overlayText(key);
	};
	Rendered rendered;
	std::shared_ptr<const Emblem> emblem;
	const char *widthKey = kWidth;
	if (rating) {
		static const Feed nothing;
		const Feed &f = rated ? *rated : nothing;
		look.rating.language = overlayLanguage();
		RatingCard card = buildRatingCard(p->layout, f.standing, f.ratingBattles, look.rating, translate);
		const bool strip = look.ratingLook == Renderer::RatingLook::Strip;
		// A strip is short of room: a main source asks for the nickname there
		// apart. A copy shows another player, so its own setting decides.
		if (strip && !s.isCopy ? look.stripNickname : showNickname)
			card.nickname = nickname;
		style.minWidth = look.ratingWidth;
		widthKey = strip ? kStripWidth : kCardWidth;
		rendered = p->renderer->render(card, look.ratingLook, style);
		if (!rendered.emblem.isEmpty())
			emblem = p->emblems->get(card.league, qRound(rendered.emblem.width()), style.opacity);
	} else {
		static const Session empty;
		look.table.language = overlayLanguage();
		Table table = buildTable(p->layout, regular ? regular->session : empty, p->catalog->catalog(),
					 look.table, translate);
		if (showNickname)
			table.caption = nickname;
		rendered = p->renderer->render(table, style);
	}

	std::lock_guard<std::mutex> lock(s.mu);
	s.cx = static_cast<uint32_t>(rendered.image.width());
	s.cy = static_cast<uint32_t>(rendered.image.height());
	s.bodyCx = static_cast<uint32_t>(rendered.bodyWidth);
	s.widthKey = widthKey;
	s.pending = std::move(rendered);
	s.pendingEmblem = std::move(emblem);
	s.hasPending = true;
}

void requestRender(const std::weak_ptr<OverlaySource> &weak)
{
	if (!QCoreApplication::instance())
		return;
	QMetaObject::invokeMethod(
		QCoreApplication::instance(),
		[weak] {
			if (auto s = weak.lock())
				renderSource(*s);
		},
		Qt::QueuedConnection);
}

void readSettings(OverlaySource &s, obs_data_t *settings)
{
	TableOptions o;
	const QString rows = QString::fromUtf8(obs_data_get_string(settings, kRows));
	o.rows = rows == QLatin1String("selected") ? TableOptions::Rows::Selected
		 : rows == QLatin1String("totals") ? TableOptions::Rows::TotalsOnly
						   : TableOptions::Rows::All;
	o.sortBy = QString::fromUtf8(obs_data_get_string(settings, kSortBy));
	o.ascending = QString::fromUtf8(obs_data_get_string(settings, kSortDir)) == QLatin1String("asc");
	o.maxRows = static_cast<int>(obs_data_get_int(settings, kMaxRows));
	o.showHeader = obs_data_get_bool(settings, kShowHeader);
	o.showTotal = obs_data_get_bool(settings, kShowTotal);
	if (Plugin *p = plugin()) {
		for (const QString &id : columnOrder(p->layout, settings))
			if (obs_data_get_bool(settings, columnKey(id).constData()))
				o.columns.append(id);
	}
	for (obs_data_item_t *item = obs_data_first(settings); item; obs_data_item_next(&item)) {
		const QString name = QString::fromUtf8(obs_data_item_get_name(item));
		if (name.startsWith(QLatin1String("tank_")) && obs_data_item_gettype(item) == OBS_DATA_BOOLEAN &&
		    obs_data_item_get_bool(item))
			o.selectedTanks.insert(name.mid(5).toInt());
	}

	RatingOptions ro;
	ro.columns = ratingColumns(settings);
	ro.showPlace = obs_data_get_bool(settings, kRatingPlace);
	ro.showProgress = obs_data_get_bool(settings, kRatingProgress);

	Style st;
	st.font = readFont(settings, kFont);

	if (Plugin *p = plugin()) {
		for (const Column &c : p->layout.columns()) {
			st.columnColors.insert(c.id, toColor(obs_data_get_int(settings, colorKey(c.id).constData())));
			if (c.kind == Column::Kind::Value)
				st.ranges.insert(c.id, columnRanges(c, settings));
		}
	}
	st.header = toColor(obs_data_get_int(settings, kColorHeader));
	st.labelsInside = QString::fromUtf8(obs_data_get_string(settings, kHeaderPlace)) == QLatin1String("inside");
	st.minWidth = static_cast<int>(obs_data_get_int(settings, kWidth));
	st.total = toColor(obs_data_get_int(settings, kColorTotal));
	// The block's colour and its transparency are set apart, as the streamer
	// thinks of them.
	st.block = toColor(obs_data_get_int(settings, kBlockColor));
	st.block.setAlphaF(
		static_cast<float>(std::clamp<long long>(obs_data_get_int(settings, kBlockOpacity), 0, 100)) / 100.0f);
	st.border = toColor(obs_data_get_int(settings, kBorderColor));
	st.borderWidth = static_cast<int>(obs_data_get_int(settings, kBorderWidth));
	st.radius = static_cast<int>(obs_data_get_int(settings, kCornerRadius));
	st.opacity = static_cast<double>(obs_data_get_int(settings, kOpacity)) / 100.0;
	st.paddingX = static_cast<int>(obs_data_get_int(settings, kPaddingX));
	st.paddingY = static_cast<int>(obs_data_get_int(settings, kPaddingY));
	st.columnSpacing = static_cast<int>(obs_data_get_int(settings, kColumnSpacing));
	st.rowSpacing = static_cast<int>(obs_data_get_int(settings, kRowSpacing));

	st.rating.icon = obs_data_get_bool(settings, kRatingIcon);
	st.rating.value = toColor(obs_data_get_int(settings, kColorRating));
	st.rating.ranges = parseRanges(QString::fromUtf8(obs_data_get_string(settings, rangesKey(kRatingRangesId))));
	st.rating.up = toColor(obs_data_get_int(settings, kColorUp));
	st.rating.down = toColor(obs_data_get_int(settings, kColorDown));
	st.rating.nickname = toColor(obs_data_get_int(settings, kColorRatingNickname));

	Look look;
	look.stats = readStats(settings);
	look.table = o;
	look.ratingLook = readRatingLook(settings);
	look.rating = ro;
	look.ratingWidth = static_cast<int>(
		obs_data_get_int(settings, look.ratingLook == Renderer::RatingLook::Strip ? kStripWidth : kCardWidth));
	look.stripNickname = obs_data_get_bool(settings, kStripNickname);
	look.style = st;

	std::lock_guard<std::mutex> lock(s.mu);
	s.look = look;
	s.nickname.show = obs_data_get_bool(settings, kShowNickname);
	s.nickname.font = readFont(settings, kNicknameFont);
	s.nickname.color = toColor(obs_data_get_int(settings, kColorNickname));
	s.logo = readLogo(settings);
}

// What the sources show beyond the key's own regular battles goes to the
// client, which subscribes to it: the copies' accounts, and rating battles
// where a source shows them.
void syncWatched()
{
	if (!QCoreApplication::instance())
		return;
	QMetaObject::invokeMethod(
		QCoreApplication::instance(),
		[] {
			Plugin *p = plugin();
			if (!p)
				return;
			QList<AccountRef> refs;
			for (const auto &s : allSources()) {
				AccountRef account;
				QString styleFrom;
				Stats stats = Stats::Regular;
				{
					std::lock_guard<std::mutex> lock(s->mu);
					account = s->account;
					styleFrom = s->styleFrom;
					stats = s->look.stats;
				}
				if (s->isCopy) {
					const auto main = mainFor(styleFrom);
					if (!main || account.isOwn())
						continue;
					std::lock_guard<std::mutex> lock(main->mu);
					stats = main->look.stats;
				}
				if (stats != Stats::Rating)
					refs.append(account);
				if (stats != Stats::Regular) {
					account.rating = true;
					refs.append(account);
				}
			}
			p->client->setWatched(refs);
		},
		Qt::QueuedConnection);
}

void requestRenderAll()
{
	if (QCoreApplication::instance())
		QMetaObject::invokeMethod(
			QCoreApplication::instance(), [] { renderAllSources(); }, Qt::QueuedConnection);
}

void readCopySettings(OverlaySource &s, obs_data_t *settings)
{
	bool ok = false;
	const qint64 id = QString::fromUtf8(obs_data_get_string(settings, kAccountId)).trimmed().toLongLong(&ok);
	std::lock_guard<std::mutex> lock(s.mu);
	s.account.id = ok && id > 0 ? id : 0;
	s.account.realm = QString::fromUtf8(obs_data_get_string(settings, kAccountRealm));
	s.styleFrom = QString::fromUtf8(obs_data_get_string(settings, kStyleFrom));
	s.nickname.show = obs_data_get_bool(settings, kShowNickname);
	s.nickname.font = readFont(settings, kNicknameFont);
	s.nickname.color = toColor(obs_data_get_int(settings, kColorNickname));
	s.logo = readLogo(settings);
}

std::shared_ptr<OverlaySource> *holder(void *data)
{
	return static_cast<std::shared_ptr<OverlaySource> *>(data);
}

const char *getName(void *)
{
	return obs_module_text("BlitzSessionStats");
}

// Runs a dialog opened from a source's properties.
std::atomic<int> g_dialogs{0};

bool runDialog(QDialog &dialog)
{
	++g_dialogs;
	const bool accepted = dialog.exec() == QDialog::Accepted;
	--g_dialogs;
	return accepted;
}

// Regular battles to rating ones and back, for a hotkey. From "by the last
// battle" it goes to what is not on screen.
void switchStats(void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (!pressed)
		return;
	auto *source = static_cast<obs_source_t *>(data);
	bool rating = false;
	for (const auto &s : allSources())
		if (s->source == source)
			rating = s->widthKey.load() != kWidth;
	obs_data_t *settings = obs_source_get_settings(source);
	obs_data_set_string(settings, kStats, rating ? "regular" : "rating");
	obs_source_update(source, settings);
	obs_data_release(settings);
	// A properties window open meanwhile; not under a dialog opened from it,
	// which still needs those properties.
	if (g_dialogs.load() == 0)
		obs_source_update_properties(source);
}

void *create(obs_data_t *settings, obs_source_t *source)
{
	auto s = std::make_shared<OverlaySource>();
	s->source = source;
	readSettings(*s, settings);
	{
		std::lock_guard<std::mutex> lock(g_registryMu);
		g_registry.push_back(s);
	}
	obs_hotkey_register_source(source, "blitz_session_stats.switch", obs_module_text("Hotkey.Switch"), switchStats,
				   source);
	syncWatched();
	requestRender(s);
	return new std::shared_ptr<OverlaySource>(std::move(s));
}

void destroy(void *data)
{
	std::shared_ptr<OverlaySource> s = std::move(*holder(data));
	delete holder(data);
	{
		std::lock_guard<std::mutex> lock(g_registryMu);
		g_registry.erase(std::remove_if(g_registry.begin(), g_registry.end(),
						[&](const std::weak_ptr<OverlaySource> &w) {
							auto locked = w.lock();
							return !locked || locked == s;
						}),
				 g_registry.end());
	}
	if (s->texture || s->emblemTexture) {
		obs_enter_graphics();
		gs_texture_destroy(s->texture);
		gs_texture_destroy(s->emblemTexture);
		obs_leave_graphics();
		s->texture = s->emblemTexture = nullptr;
	}
	syncWatched();
	if (!s->isCopy)
		requestRenderAll(); // copies that looked like it find another
}

void update(void *data, obs_data_t *settings)
{
	auto &s = *holder(data);
	readSettings(*s, settings);
	syncWatched();
	requestRenderAll(); // the copies look like it
}

void getDefaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, kRows, "all");
	obs_data_set_default_string(settings, kSortBy, "");
	obs_data_set_default_string(settings, kSortDir, "desc");
	obs_data_set_default_string(settings, kColumnOrder, "");
	obs_data_set_default_int(settings, kMaxRows, 0);
	obs_data_set_default_int(settings, kWidth, 0);
	obs_data_set_default_bool(settings, kShowHeader, true);
	obs_data_set_default_string(settings, kHeaderPlace, "top");
	obs_data_set_default_bool(settings, kShowTotal, true);
	const RatingStyle rating;
	obs_data_set_default_string(settings, kSection, "content");
	obs_data_set_default_string(settings, kStats, "regular");
	obs_data_set_default_string(settings, kRatingLook, "card");
	obs_data_set_default_bool(settings, kRatingIcon, true);
	obs_data_set_default_bool(settings, kRatingPlace, true);
	obs_data_set_default_bool(settings, kRatingProgress, true);
	obs_data_set_default_string(settings, kRatingColumns, "battles,winrate,damage");
	obs_data_set_default_int(settings, kCardWidth, 0);
	obs_data_set_default_int(settings, kStripWidth, 0);
	obs_data_set_default_bool(settings, kStripNickname, false);
	obs_data_set_default_int(settings, kColorRating, fromColor(rating.value));
	obs_data_set_default_int(settings, kColorUp, fromColor(rating.up));
	obs_data_set_default_int(settings, kColorDown, fromColor(rating.down));
	obs_data_set_default_int(settings, kColorRatingNickname, fromColor(rating.nickname));
	nicknameDefaults(settings);
	logoDefaults(settings);
	if (Plugin *p = plugin()) {
		for (const Column &c : p->layout.columns())
			obs_data_set_default_bool(settings, columnKey(c.id).constData(), c.visibleByDefault);
	}

	obs_data_t *font = obs_data_create();
	obs_data_set_default_string(font, "face", defaultFontFace());
	obs_data_set_default_string(font, "style", "Regular");
	obs_data_set_default_int(font, "size", 28);
	obs_data_set_default_int(font, "flags", 0);
	obs_data_set_default_obj(settings, kFont, font);
	obs_data_release(font);

	const Style st;
	if (Plugin *p = plugin()) {
		for (const Column &c : p->layout.columns())
			obs_data_set_default_int(settings, colorKey(c.id).constData(),
						 fromColor(defaultColumnColor(c)));
	}
	obs_data_set_default_int(settings, kColorHeader, fromColor(st.header));
	obs_data_set_default_int(settings, kColorTotal, fromColor(st.total));
	QColor block = st.block;
	block.setAlpha(255);
	obs_data_set_default_int(settings, kBlockColor, fromColor(block));
	obs_data_set_default_int(settings, kBlockOpacity, std::lround(st.block.alphaF() * 100));
	obs_data_set_default_int(settings, kBorderColor, fromColor(st.border));
	obs_data_set_default_int(settings, kBorderWidth, st.borderWidth);
	obs_data_set_default_int(settings, kCornerRadius, st.radius);
	obs_data_set_default_int(settings, kOpacity, 100);
	obs_data_set_default_int(settings, kPaddingX, st.paddingX);
	obs_data_set_default_int(settings, kPaddingY, st.paddingY);
	obs_data_set_default_int(settings, kColumnSpacing, st.columnSpacing);
	obs_data_set_default_int(settings, kRowSpacing, st.rowSpacing);
}

// A button's text: what it sets, and what is chosen now.
QByteArray columnsButton(const char *label, const QStringList &ids)
{
	QStringList names;
	if (Plugin *p = plugin())
		for (const QString &id : ids)
			for (const Column &c : p->layout.columns())
				if (c.id == id)
					names.append(columnLabel(c));
	QString list = names.isEmpty() ? QStringLiteral("—") : names.join(QStringLiteral(" · "));
	if (list.size() > 60)
		list = list.left(59).trimmed() + QStringLiteral("…");
	return uiText(label).arg(list).toUtf8();
}

QStringList tableColumns(obs_data_t *settings)
{
	QStringList ids;
	if (Plugin *p = plugin())
		for (const QString &id : columnOrder(p->layout, settings))
			if (obs_data_get_bool(settings, columnKey(id).constData()))
				ids.append(id);
	return ids;
}

bool connectionFine()
{
	Plugin *p = plugin();
	const auto state = p ? p->client->state() : StatsClient::State::NoKey;
	return state == StatsClient::State::Live || state == StatsClient::State::Loading ||
	       state == StatsClient::State::Connecting;
}

// The sections there are for the statistics chosen. Both kinds of battles have
// what they show set apart.
void fillSections(obs_property_t *list, Stats stats)
{
	obs_property_list_clear(list);
	const bool both = stats == Stats::Auto;
	const auto add = [list](const char *text, const char *value) {
		obs_property_list_add_string(list, obs_module_text(text), value);
	};
	if (stats != Stats::Rating)
		add(both ? "Section.ContentTable" : "Section.Content", "content");
	if (stats != Stats::Regular)
		add(both ? "Section.ContentRating" : "Section.Content", "rating");
	add("Section.Look", "look");
	add("Section.Colors", "colors");
	add("Section.Sizes", "sizes");
	add("Section.Nickname", "nickname");
	add("Section.Logo", "logo");
	add("Section.Connection", "connection");
}

// The properties are one section at a time, and in it only what the chosen
// statistics and look use.
bool viewModified(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	const Stats stats = readStats(settings);
	const bool table = stats != Stats::Rating;
	const bool rating = stats != Stats::Regular;
	const bool strip = rating && readRatingLook(settings) == Renderer::RatingLook::Strip;
	const bool card = rating && !strip;

	QByteArray section = obs_data_get_string(settings, kSection);
	if ((section == "content" && !table) || (section == "rating" && !rating)) {
		section = table ? "content" : "rating";
		obs_data_set_string(settings, kSection, section.constData());
	}
	fillSections(obs_properties_get(props, kSection), stats);

	const auto show = [props](const char *name, bool visible) {
		obs_property_set_visible(obs_properties_get(props, name), visible);
	};
	const auto is = [settings](const char *key, const char *value) {
		return std::strcmp(obs_data_get_string(settings, key), value) == 0;
	};
	show(kRatingLook, rating);

	bool open = section == "content";
	const bool totals = is(kRows, "totals");
	show("columns_edit", open);
	show(kRows, open);
	show(kTanksGroup, open && is(kRows, "selected"));
	show(kSortBy, open && !totals);
	show(kSortDir, open && !totals && !is(kSortBy, ""));
	show(kMaxRows, open && !totals);
	show(kShowTotal, open && !totals);
	show(kShowHeader, open);
	show(kHeaderPlace, open && obs_data_get_bool(settings, kShowHeader));

	open = section == "rating";
	Plugin *p = plugin();
	show("rating_unsupported",
	     open && p && p->client->state() == StatsClient::State::Live && !p->client->hasRating());
	show("rating_columns_edit", open);
	show(kRatingIcon, open);
	show(kRatingPlace, open);
	show(kRatingProgress, open && card);

	open = section == "look";
	for (const char *key : {kFont, kBlockColor, kBlockOpacity, kBorderColor, kBorderWidth, kCornerRadius, kOpacity})
		show(key, open);

	open = section == "colors";
	show("ranges_edit", open);
	show(kColorHeader, open);
	show(kColorTotal, open && table);
	show(kColorUp, open && rating);
	show(kColorDown, open && rating);

	open = section == "sizes";
	show(kWidth, open && table);
	show(kCardWidth, open && card);
	show(kStripWidth, open && strip);
	show(kPaddingX, open);
	show(kPaddingY, open);
	show(kColumnSpacing, open && table);
	show(kRowSpacing, open && table);

	open = section == "nickname";
	show(kShowNickname, open && (table || card));
	show(kStripNickname, open && strip);
	show(kNicknameFont, open && table);
	show(kColorNickname, open && table);
	show(kColorRatingNickname, open && rating);

	showLogoSettings(props, settings, section == "logo");

	// Trouble with the connection is told whatever is open.
	open = section == "connection";
	show("connection_state", open || !connectionFine());
	show("connection", open || !connectionFine());

	obs_property_set_description(obs_properties_get(props, "columns_edit"),
				     columnsButton("Prop.ColumnsEdit", tableColumns(settings)).constData());
	obs_property_set_description(obs_properties_get(props, "rating_columns_edit"),
				     columnsButton("Rating.ColumnsEdit", ratingColumns(settings)).constData());
	return true;
}

// What the connection is doing, in a line, and the window that sets it up.
void addConnection(obs_properties_t *props)
{
	const bool fine = connectionFine();
	QString text = connectionSummary();
	if (fine)
		text += QStringLiteral(" · ") + uiText("Prop.Version").arg(QString::fromUtf8(PLUGIN_VERSION));
	obs_property_t *info =
		obs_properties_add_text(props, "connection_state", text.toUtf8().constData(), OBS_TEXT_INFO);
	if (!fine)
		obs_property_text_set_info_type(info, OBS_TEXT_INFO_WARNING);
	obs_properties_add_button2(
		props, "connection", obs_module_text("Prop.Connection"),
		[](obs_properties_t *, obs_property_t *, void *) {
			openSettings();
			return false;
		},
		nullptr);
}

// The "Columns…" button: which columns, in what order.
bool editColumns(obs_properties_t *props, obs_property_t *, void *priv)
{
	auto *source = static_cast<obs_source_t *>(priv);
	Plugin *p = plugin();
	if (!source || !p)
		return false;

	obs_data_t *settings = obs_source_get_settings(source);
	QList<ColumnsDialog::Item> items;
	for (const QString &id : columnOrder(p->layout, settings)) {
		for (const Column &c : p->layout.columns())
			if (c.id == id)
				items.append(
					{id, columnLabel(c), obs_data_get_bool(settings, columnKey(id).constData())});
	}

	ColumnsDialog dialog(uiText("Columns.Title"), items, QApplication::activeWindow());
	const bool accepted = runDialog(dialog);
	if (accepted) {
		QStringList order;
		for (const ColumnsDialog::Item &it : dialog.items()) {
			order.append(it.id);
			obs_data_set_bool(settings, columnKey(it.id).constData(), it.visible);
		}
		obs_data_set_string(settings, kColumnOrder, order.join(QLatin1Char(',')).toUtf8().constData());
		obs_source_update(source, settings);
		viewModified(props, nullptr, settings);
	}
	obs_data_release(settings);
	return accepted;
}

// The same for the rating's figures: the shown ones first, in their order.
bool editRatingColumns(obs_properties_t *props, obs_property_t *, void *priv)
{
	auto *source = static_cast<obs_source_t *>(priv);
	Plugin *p = plugin();
	if (!source || !p)
		return false;

	obs_data_t *settings = obs_source_get_settings(source);
	const QStringList shown = ratingColumns(settings);
	QList<ColumnsDialog::Item> items;
	for (const QString &id : orderedColumnIds(p->layout, shown))
		for (const Column &c : p->layout.columns())
			if (c.id == id && c.kind == Column::Kind::Value)
				items.append({id, columnLabel(c), shown.contains(id)});

	ColumnsDialog dialog(uiText("Columns.Figures"), items, QApplication::activeWindow());
	const bool accepted = runDialog(dialog);
	if (accepted) {
		QStringList ids;
		for (const ColumnsDialog::Item &it : dialog.items())
			if (it.visible)
				ids.append(it.id);
		obs_data_set_string(settings, kRatingColumns, ids.join(QLatin1Char(',')).toUtf8().constData());
		obs_source_update(source, settings);
		viewModified(props, nullptr, settings);
	}
	obs_data_release(settings);
	return accepted;
}

// Bands as the leagues have them, for the rating's number.
QList<ValueRange> leagueRanges()
{
	return parseRanges(QStringLiteral("-:#d0a070;3000:#ffd24a;4000:#e6dcb8;5000:#c88bff"));
}

// The "Colours of the values…" button: every figure shown, the rating first.
bool editRanges(obs_properties_t *, obs_property_t *, void *priv)
{
	auto *source = static_cast<obs_source_t *>(priv);
	Plugin *p = plugin();
	if (!source || !p)
		return false;

	obs_data_t *settings = obs_source_get_settings(source);
	const Stats stats = readStats(settings);
	QStringList shown = stats == Stats::Rating ? QStringList() : tableColumns(settings);
	if (stats != Stats::Regular)
		for (const QString &id : ratingColumns(settings))
			if (!shown.contains(id))
				shown.append(id);

	QList<RangesDialog::ColumnInfo> columns;
	QString selected;
	if (stats != Stats::Regular) {
		RangesDialog::ColumnInfo rating;
		rating.id = QString::fromLatin1(kRatingRangesId);
		rating.label = uiText("Rating.Value");
		rating.color = toColor(obs_data_get_int(settings, kColorRating));
		rating.defaultColor = toColor(obs_data_get_default_int(settings, kColorRating));
		rating.byValue = true;
		rating.ranges = parseRanges(
			QString::fromUtf8(obs_data_get_string(settings, rangesKey(kRatingRangesId).constData())));
		rating.firstFrom = 3000;
		rating.step = 1000;
		rating.preset = leagueRanges();
		rating.presetLabel = uiText("Ranges.Leagues");
		columns.append(rating);
		selected = rating.id;
	}
	for (const QString &id : shown) {
		for (const Column &c : p->layout.columns()) {
			if (c.id != id || c.kind == Column::Kind::ClassIcon)
				continue;
			RangesDialog::ColumnInfo info;
			info.id = c.id;
			info.label = columnLabel(c);
			info.color = toColor(obs_data_get_int(settings, colorKey(c.id).constData()));
			info.defaultColor = defaultColumnColor(c);
			info.byValue = c.kind == Column::Kind::Value;
			info.decimals = c.decimals;
			info.suffix = c.suffix;
			info.defaults = c.ranges;
			info.ranges = columnRanges(c, settings);
			columns.append(info);
			if (selected.isEmpty() && !c.ranges.isEmpty())
				selected = c.id;
		}
	}

	RangesDialog dialog(columns, selected, QApplication::activeWindow());
	if (runDialog(dialog)) {
		for (qsizetype i = 0; i < columns.size(); ++i) {
			const RangesDialog::ColumnInfo &was = columns[i];
			const RangesDialog::ColumnInfo &now = dialog.columns()[i];
			const bool isRating = was.id == QLatin1String(kRatingRangesId);
			if (now.color != was.color)
				obs_data_set_int(settings, isRating ? kColorRating : colorKey(was.id).constData(),
						 fromColor(now.color));
			if (now.ranges == was.ranges)
				continue;
			// The template's own are left to the template.
			if (now.ranges == now.defaults)
				obs_data_unset_user_value(settings, rangesKey(was.id).constData());
			else
				obs_data_set_string(settings, rangesKey(was.id).constData(),
						    formatRanges(now.ranges).toUtf8().constData());
		}
		obs_source_update(source, settings);
	}
	obs_data_release(settings);
	return false;
}

obs_property_t *addList(obs_properties_t *props, const char *key, const char *label,
			const std::initializer_list<std::pair<const char *, const char *>> &items)
{
	obs_property_t *list = obs_properties_add_list(props, key, obs_module_text(label), OBS_COMBO_TYPE_LIST,
						       OBS_COMBO_FORMAT_STRING);
	for (const auto &[text, value] : items)
		obs_property_list_add_string(list, obs_module_text(text), value);
	return list;
}

obs_property_t *addPixels(obs_properties_t *props, const char *key, const char *label, int max, int step = 1)
{
	obs_property_t *p = obs_properties_add_int(props, key, obs_module_text(label), 0, max, step);
	obs_property_int_set_suffix(p, " px");
	return p;
}

// What the source shows of the regular battles.
void addTableContent(obs_properties_t *g, obs_source_t *source)
{
	Plugin *p = plugin();
	obs_properties_add_button2(g, "columns_edit", "", editColumns, source);
	obs_property_t *rows = addList(g, kRows, "Prop.Rows",
				       {{"Rows.All", "all"}, {"Rows.Selected", "selected"}, {"Rows.Totals", "totals"}});
	obs_property_set_modified_callback(rows, viewModified);

	obs_property_t *sortBy = addList(g, kSortBy, "Prop.Sort", {{"Sort.Last", ""}});
	if (p) {
		for (const Column &c : p->layout.columns())
			obs_property_list_add_string(sortBy, columnLabel(c).toUtf8().constData(),
						     c.id.toUtf8().constData());
	}
	obs_property_set_modified_callback(sortBy, viewModified);
	addList(g, kSortDir, "Prop.SortDir", {{"SortDir.Desc", "desc"}, {"SortDir.Asc", "asc"}});
	obs_properties_add_int(g, kMaxRows, obs_module_text("Prop.MaxRows"), 0, 100, 1);

	obs_property_t *showHeader = obs_properties_add_bool(g, kShowHeader, obs_module_text("Prop.ShowHeader"));
	obs_property_set_modified_callback(showHeader, viewModified);
	addList(g, kHeaderPlace, "Prop.HeaderPlace", {{"HeaderPlace.Top", "top"}, {"HeaderPlace.Inside", "inside"}});
	obs_properties_add_bool(g, kShowTotal, obs_module_text("Prop.ShowTotal"));

	// The vehicles of the current session: the streamer picks from what is
	// actually being played.
	obs_properties_t *tanks = obs_properties_create();
	const QString lang = QString::fromUtf8(obs_get_locale()).left(2);
	if (p && !p->client->session().isEmpty()) {
		for (const TankTotals &t : p->client->session().ordered(Session::Order::LastPlayed)) {
			const Vehicle *v = p->catalog->catalog().find(t.tankId);
			const QString label = v ? QStringLiteral("%1 %2").arg(romanTier(v->tier), v->name(lang))
						: QStringLiteral("#%1").arg(t.tankId);
			obs_properties_add_bool(tanks, tankKey(t.tankId).constData(), label.toUtf8().constData());
		}
	} else {
		obs_properties_add_text(tanks, "tanks_empty", obs_module_text("Prop.TanksEmpty"), OBS_TEXT_INFO);
	}
	obs_properties_add_button2(
		tanks, "tanks_refresh", obs_module_text("Prop.RefreshTanks"),
		[](obs_properties_t *, obs_property_t *, void *) { return true; }, nullptr);
	obs_properties_add_group(g, kTanksGroup, obs_module_text("Prop.Tanks"), OBS_GROUP_NORMAL, tanks);
}

// And of the rating ones.
void addRatingContent(obs_properties_t *g, obs_source_t *source)
{
	obs_property_t *old =
		obs_properties_add_text(g, "rating_unsupported", obs_module_text("Rating.Unsupported"), OBS_TEXT_INFO);
	obs_property_text_set_info_type(old, OBS_TEXT_INFO_WARNING);
	obs_properties_add_button2(g, "rating_columns_edit", "", editRatingColumns, source);
	obs_properties_add_bool(g, kRatingIcon, obs_module_text("Rating.ShowIcon"));
	obs_properties_add_bool(g, kRatingPlace, obs_module_text("Rating.ShowPlace"));
	obs_properties_add_bool(g, kRatingProgress, obs_module_text("Rating.ShowProgress"));
}

obs_properties_t *getProperties(void *data)
{
	obs_source_t *source = data ? (*holder(data))->source : nullptr;
	obs_properties_t *props = obs_properties_create();

	obs_property_t *stats =
		addList(props, kStats, "Prop.Stats",
			{{"Stats.Regular", "regular"}, {"Stats.Rating", "rating"}, {"Stats.Auto", "auto"}});
	obs_property_set_modified_callback(stats, viewModified);
	obs_property_set_long_description(stats, obs_module_text("Prop.StatsHint"));
	obs_property_t *look = addList(props, kRatingLook, "Prop.RatingLook",
				       {{"RatingLook.Card", "card"}, {"RatingLook.Strip", "strip"}});
	obs_property_set_modified_callback(look, viewModified);
	obs_property_t *section = addList(props, kSection, "Prop.Section", {});
	fillSections(section, Stats::Regular);
	obs_property_set_modified_callback(section, viewModified);

	addConnection(props);
	addTableContent(props, source);
	addRatingContent(props, source);

	// The font, and the block every data row — or the whole card — sits in.
	obs_properties_add_font(props, kFont, obs_module_text("Prop.Font"));
	obs_properties_add_color(props, kBlockColor, obs_module_text("Prop.BlockColor"));
	obs_properties_add_int_slider(props, kBlockOpacity, obs_module_text("Prop.BlockOpacity"), 0, 100, 1);
	obs_properties_add_color_alpha(props, kBorderColor, obs_module_text("Prop.BorderColor"));
	addPixels(props, kBorderWidth, "Prop.BorderWidth", 20);
	addPixels(props, kCornerRadius, "Prop.CornerRadius", 100);
	obs_properties_add_int_slider(props, kOpacity, obs_module_text("Prop.Opacity"), 0, 100, 1);

	obs_properties_add_button2(props, "ranges_edit", obs_module_text("Prop.RangesEdit"), editRanges, source);
	obs_properties_add_color_alpha(props, kColorUp, obs_module_text("Rating.Up"));
	obs_properties_add_color_alpha(props, kColorDown, obs_module_text("Rating.Down"));
	obs_properties_add_color_alpha(props, kColorHeader, obs_module_text("Prop.ColorHeader"));
	obs_property_set_long_description(obs_properties_add_color_alpha(props, kColorTotal,
									 obs_module_text("Prop.ColorTotal")),
					  obs_module_text("Prop.ColorTotalHint"));

	for (const auto &[key, label] : {std::pair{kWidth, "Prop.Width"}, std::pair{kCardWidth, "Rating.CardWidth"},
					 std::pair{kStripWidth, "Rating.StripWidth"}})
		obs_property_set_long_description(addPixels(props, key, label, 4000, 10),
						  obs_module_text("Prop.WidthHint"));
	addPixels(props, kPaddingX, "Prop.PaddingX", 200);
	addPixels(props, kPaddingY, "Prop.PaddingY", 200);
	addPixels(props, kColumnSpacing, "Prop.ColumnSpacing", 200);
	addPixels(props, kRowSpacing, "Prop.RowSpacing", 200);

	addNickname(props);
	obs_properties_add_bool(props, kStripNickname, obs_module_text("Rating.StripNickname"));
	obs_properties_add_color_alpha(props, kColorRatingNickname, obs_module_text("Rating.ColorNickname"));
	addLogo(props);

	if (source) {
		obs_data_t *settings = obs_source_get_settings(source);
		viewModified(props, nullptr, settings);
		obs_data_release(settings);
	}
	return props;
}

uint32_t getWidth(void *data)
{
	return (*holder(data))->cx.load();
}

uint32_t getHeight(void *data)
{
	return (*holder(data))->cy.load();
}

// Uploads an image, into the texture there is when it has the same size. A
// null image leaves none.
void upload(gs_texture_t *&texture, const QImage &image, bool dynamic)
{
	const auto w = static_cast<uint32_t>(image.width());
	const auto h = static_cast<uint32_t>(image.height());
	if (texture &&
	    (!dynamic || image.isNull() || gs_texture_get_width(texture) != w || gs_texture_get_height(texture) != h)) {
		gs_texture_destroy(texture);
		texture = nullptr;
	}
	if (image.isNull())
		return;
	const uint8_t *bits = image.constBits();
	if (texture)
		gs_texture_set_image(texture, bits, static_cast<uint32_t>(image.bytesPerLine()), false);
	else
		texture = gs_texture_create(w, h, GS_RGBA, 1, &bits, dynamic ? GS_DYNAMIC : 0);
}

void videoRender(void *data, gs_effect_t *effect)
{
	OverlaySource &s = **holder(data);

	Rendered rendered;
	std::shared_ptr<const Emblem> emblem;
	bool changed = false;
	{
		std::lock_guard<std::mutex> lock(s.mu);
		if (s.hasPending) {
			rendered = std::move(s.pending);
			s.pending = Rendered();
			emblem = std::move(s.pendingEmblem);
			s.hasPending = false;
			changed = true;
		}
	}
	if (changed) {
		upload(s.texture, rendered.image, true);
		s.emblemRect = rendered.emblem;
		if (emblem != s.emblem) {
			upload(s.emblemTexture, emblem ? emblem->atlas : QImage(), false);
			s.emblem = emblem;
		}
	}
	if (!s.texture)
		return;

	const bool previous = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(true);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
	gs_eparam_t *const param = gs_effect_get_param_by_name(effect, "image");
	gs_effect_set_texture_srgb(param, s.texture);
	gs_draw_sprite(s.texture, 0, gs_texture_get_width(s.texture), gs_texture_get_height(s.texture));
	if (s.emblem && s.emblemTexture) {
		// All frames are in the texture; a new one costs no upload.
		const Emblem &e = *s.emblem;
		const int frame = e.frameAt(obs_get_video_frame_time());
		const auto side = static_cast<uint32_t>(e.frameSide);
		const auto k = static_cast<float>(s.emblemRect.width() / e.frameSide);
		gs_matrix_push();
		gs_matrix_translate3f(static_cast<float>(s.emblemRect.x()), static_cast<float>(s.emblemRect.y()), 0.0f);
		gs_matrix_scale3f(k, k, 1.0f);
		gs_effect_set_texture_srgb(param, s.emblemTexture);
		gs_draw_sprite_subregion(s.emblemTexture, 0, static_cast<uint32_t>(frame % e.columns) * side,
					 static_cast<uint32_t>(frame / e.columns) * side, side, side);
		gs_matrix_pop();
	}
	gs_blend_state_pop();
	gs_enable_framebuffer_srgb(previous);
}

} // namespace

namespace {

const char *getCopyName(void *)
{
	return obs_module_text("BlitzSessionStatsAccount");
}

void *createCopy(obs_data_t *settings, obs_source_t *source)
{
	auto s = std::make_shared<OverlaySource>();
	s->source = source;
	s->isCopy = true;
	readCopySettings(*s, settings);
	{
		std::lock_guard<std::mutex> lock(g_registryMu);
		g_registry.push_back(s);
	}
	syncWatched();
	requestRender(s);
	return new std::shared_ptr<OverlaySource>(std::move(s));
}

void updateCopy(void *data, obs_data_t *settings)
{
	auto &s = *holder(data);
	readCopySettings(*s, settings);
	syncWatched();
	requestRender(s);
}

void getCopyDefaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, kAccountId, "");
	obs_data_set_default_string(settings, kAccountRealm, "eu");
	obs_data_set_default_string(settings, kStyleFrom, "");
	nicknameDefaults(settings);
	logoDefaults(settings);
}

// What the server says about the copy's account, for its properties.
QString copyStatus(const AccountRef &ref)
{
	Plugin *p = plugin();
	if (!p)
		return QString();
	if (ref.id <= 0)
		return uiText("Copy.NoAccount");
	const Feed *f = p->client->feed(ref);
	if (!f)
		return uiText("Copy.Waiting");
	switch (f->status) {
	case Feed::Status::Waiting:
		return uiText("Copy.Waiting");
	case Feed::Status::Loading:
	case Feed::Status::Live: {
		QString text = uiText("Copy.Live").arg(nicknameCaption(f->nickname, f->clanTag));
		if (!f->hasReading && f->ratingBattles.isEmpty())
			text += QLatin1Char('\n') + uiText("Copy.NoReading");
		return text;
	}
	case Feed::Status::Unknown:
		return uiText("Copy.Unknown");
	case Feed::Status::TooMany:
		return uiText("Copy.TooMany").arg(p->client->maxExtraAccounts());
	case Feed::Status::RealmUnavailable:
		return uiText("Copy.RealmUnavailable");
	case Feed::Status::Failed:
		return uiText("Copy.Failed").arg(f->error);
	case Feed::Status::Unsupported:
		return uiText("Copy.Unsupported");
	}
	return QString();
}

obs_properties_t *getCopyProperties(void *data)
{
	OverlaySource *s = data ? holder(data)->get() : nullptr;
	obs_properties_t *props = obs_properties_create();
	if (!connectionFine())
		addConnection(props);

	obs_property_t *id =
		obs_properties_add_text(props, kAccountId, obs_module_text("Copy.AccountId"), OBS_TEXT_DEFAULT);
	obs_property_set_long_description(id, obs_module_text("Copy.AccountIdHint"));
	obs_property_t *realm = addList(props, kAccountRealm, "Settings.Realm", {});
	for (const char *r : {"eu", "com", "asia"})
		obs_property_list_add_string(realm, obs_module_text(QByteArray("Realm.").append(r).constData()), r);

	AccountRef ref;
	bool table = true;
	if (s) {
		QString styleFrom;
		{
			std::lock_guard<std::mutex> lock(s->mu);
			ref = s->account;
			styleFrom = s->styleFrom;
		}
		if (const auto main = mainFor(styleFrom)) {
			std::lock_guard<std::mutex> lock(main->mu);
			table = main->look.stats != Stats::Rating;
			ref.rating = !table;
		}
		obs_properties_add_text(props, "copy_status", copyStatus(ref).toUtf8().constData(), OBS_TEXT_INFO);
		obs_properties_add_button2(
			props, "copy_refresh", obs_module_text("Copy.Refresh"),
			[](obs_properties_t *, obs_property_t *, void *) { return true; }, nullptr);
	}

	obs_property_t *from = addList(props, kStyleFrom, "Copy.StyleFrom", {{"Copy.StyleFirst", ""}});
	obs_property_set_long_description(from, obs_module_text("Copy.Hint"));
	for (const auto &main : allSources())
		if (!main->isCopy)
			obs_property_list_add_string(from, obs_source_get_name(main->source),
						     obs_source_get_uuid(main->source));

	addNickname(props);
	// The rating looks draw the nickname in the main source's font.
	obs_property_set_visible(obs_properties_get(props, kNicknameFont), table);
	obs_property_set_visible(obs_properties_get(props, kColorNickname), table);
	addLogo(props);
	return props;
}

} // namespace

void registerOverlaySource()
{
	obs_source_info info = {};
	info.id = kSourceId;
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_SRGB;
	info.icon_type = OBS_ICON_TYPE_TEXT;
	info.get_name = getName;
	info.create = create;
	info.destroy = destroy;
	info.update = update;
	info.get_defaults = getDefaults;
	info.get_properties = getProperties;
	info.get_width = getWidth;
	info.get_height = getHeight;
	info.video_render = videoRender;
	obs_register_source(&info);

	obs_source_info copy = info;
	copy.id = kCopySourceId;
	copy.get_name = getCopyName;
	copy.create = createCopy;
	copy.update = updateCopy;
	copy.get_defaults = getCopyDefaults;
	copy.get_properties = getCopyProperties;
	obs_register_source(&copy);
}

namespace {

// A scene item of one of our sources, found while enumerating scenes.
struct ScaledItem {
	obs_sceneitem_t *item; // referenced
	std::shared_ptr<OverlaySource> source;
};

struct ScaleScan {
	std::vector<std::shared_ptr<OverlaySource>> sources;
	std::vector<ScaledItem> found;
};

bool collectItem(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	auto &scan = *static_cast<ScaleScan *>(param);
	if (obs_sceneitem_is_group(item))
		obs_sceneitem_group_enum_items(item, collectItem, param);
	if (obs_sceneitem_get_bounds_type(item) != OBS_BOUNDS_NONE)
		return true; // a bounding box is the streamer's explicit choice to scale
	obs_source_t *source = obs_sceneitem_get_source(item);
	for (const auto &s : scan.sources) {
		if (s->source == source) {
			obs_sceneitem_addref(item);
			scan.found.push_back({item, s});
			break;
		}
	}
	return true;
}

struct PendingScale {
	vec2 scale;
	qint64 since;
};

} // namespace

void normalizeSceneScales()
{
	ScaleScan scan;
	{
		std::lock_guard<std::mutex> lock(g_registryMu);
		for (const auto &w : g_registry)
			if (auto s = w.lock())
				scan.sources.push_back(std::move(s));
	}
	if (scan.sources.empty())
		return;
	obs_enum_scenes(
		[](void *param, obs_source_t *scene) {
			obs_scene_enum_items(obs_scene_from_source(scene), collectItem, param);
			return true;
		},
		&scan);

	// Nothing is applied while a mouse button is down: during a drag OBS keeps
	// computing the scale from where the drag began, and a table rebuilt under
	// the cursor makes the frame jump. Once released, the scale has to have
	// held still briefly — a value typed in the Transform dialog arrives too.
	constexpr qint64 kSettleMs = 150;
	const bool dragging = QGuiApplication::mouseButtons() != Qt::NoButton;
	static QHash<quintptr, PendingScale> pending;
	QSet<quintptr> seen;
	const qint64 now = QDateTime::currentMSecsSinceEpoch();

	for (const ScaledItem &f : scan.found) {
		const auto key = reinterpret_cast<quintptr>(f.item);
		seen.insert(key);
		vec2 scale;
		obs_sceneitem_get_scale(f.item, &scale);
		const bool unscaled = std::fabs(scale.x - 1.0f) < 0.001f && std::fabs(scale.y - 1.0f) < 0.001f;
		if (unscaled || scale.x <= 0.0f || scale.y <= 0.0f) { // flipped: leave it be
			pending.remove(key);
			continue;
		}
		auto it = pending.find(key);
		if (it == pending.end() || it->scale.x != scale.x || it->scale.y != scale.y) {
			pending.insert(key, {scale, now});
			continue;
		}
		if (dragging || now - it->since < kSettleMs)
			continue;

		// Resizing the source in the scene means a wider table, not a larger
		// font: the new width becomes the setting and the scale goes back to
		// 1. The height follows the rows, so a vertical stretch is undone.
		// A copy's width is its main source's, like the rest of its look.
		const uint32_t cx = f.source->cx.load();
		std::shared_ptr<OverlaySource> owner = f.source;
		if (f.source->isCopy) {
			std::lock_guard<std::mutex> lock(f.source->mu);
			owner = mainFor(f.source->styleFrom);
		}
		if (cx > 0 && owner) {
			obs_data_t *settings = obs_source_get_settings(owner->source);
			// The logo keeps its size; the table takes all of the change.
			const uint32_t bodyCx = std::min(cx, f.source->bodyCx.load());
			obs_data_set_int(settings, f.source->widthKey.load(),
					 std::max(0L, std::lround(cx * scale.x) - static_cast<long>(cx - bodyCx)));
			obs_source_update(owner->source, settings);
			obs_data_release(settings);
		}
		vec2 one;
		vec2_set(&one, 1.0f, 1.0f);
		obs_sceneitem_set_scale(f.item, &one);
		pending.remove(key);
	}
	for (auto it = pending.begin(); it != pending.end();)
		it = seen.contains(it.key()) ? std::next(it) : pending.erase(it);
	for (const ScaledItem &f : scan.found)
		obs_sceneitem_release(f.item);
}

void renderAllSources()
{
	for (const auto &s : allSources())
		renderSource(*s);
}

} // namespace bss
