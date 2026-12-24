#include "settings-dialog.h"

#include "muted-label.h"
#include "plugin.h"
#include "stats-client.h"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <plugin-support.h>

#include <QComboBox>
#include <QDateTimeEdit>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace bss {

namespace {

QPointer<SettingsDialog> g_dialog;

} // namespace

SettingsDialog::SettingsDialog(QWidget *parent) : QDialog(parent)
{
	setWindowTitle(uiText("Settings.Title"));

	applyTimer_ = new QTimer(this);
	applyTimer_->setSingleShot(true);
	applyTimer_->setInterval(700);
	connect(applyTimer_, &QTimer::timeout, this, &SettingsDialog::apply);

	// What the connection is doing comes first: it is what the window is
	// opened for once the key is in.
	dot_ = new QLabel(QStringLiteral("●"));
	status_ = new QLabel;
	status_->setWordWrap(true);
	status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
	details_ = mutedLabel();
	details_->setTextInteractionFlags(Qt::TextSelectableByMouse);
	auto *reload = new QPushButton(uiText("Settings.Reload"));
	reload->setToolTip(uiText("Settings.ReloadHint"));
	connect(reload, &QPushButton::clicked, this, [this] {
		apply(); // what is in the window, the key just pasted included
		if (Plugin *p = plugin())
			p->client->reload();
	});
	auto *statusText = new QVBoxLayout;
	statusText->setSpacing(2);
	statusText->addWidget(status_);
	statusText->addWidget(details_);
	auto *statusRow = new QHBoxLayout;
	statusRow->addWidget(dot_, 0, Qt::AlignTop);
	statusRow->addLayout(statusText, 1);
	statusRow->addWidget(reload, 0, Qt::AlignTop);
	auto *line = new QFrame;
	line->setFrameShape(QFrame::HLine);

	key_ = new QLineEdit;
	key_->setEchoMode(QLineEdit::Password);
	key_->setClearButtonEnabled(true);
	key_->setPlaceholderText(uiText("Settings.KeyPlaceholder"));
	auto *show = new QToolButton;
	show->setText(uiText("Settings.ShowKey"));
	show->setCheckable(true);
	connect(show, &QToolButton::toggled, this,
		[this](bool on) { key_->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password); });
	auto *keyRow = new QHBoxLayout;
	keyRow->addWidget(key_, 1);
	keyRow->addWidget(show);
	keyHint_ = mutedLabel();
	connect(key_, &QLineEdit::textChanged, this, &SettingsDialog::updateKeyHint);
	connect(key_, &QLineEdit::textChanged, this, &SettingsDialog::applySoon);
	connect(key_, &QLineEdit::editingFinished, this, &SettingsDialog::apply);

	realm_ = new QComboBox;
	for (const char *realm : {"eu", "com", "asia"})
		realm_->addItem(uiText(QByteArray("Realm.").append(realm).constData()), QString::fromLatin1(realm));
	connect(realm_, &QComboBox::currentIndexChanged, this, &SettingsDialog::apply);

	period_ = new QComboBox;
	period_->addItem(uiText("Settings.PeriodToday"), false);
	period_->addItem(uiText("Settings.PeriodSince"), true);
	period_->setToolTip(uiText("Settings.PeriodHint"));
	sinceEdit_ = new QDateTimeEdit;
	sinceEdit_->setCalendarPopup(true);
	sinceEdit_->setDisplayFormat(QStringLiteral("dd.MM.yyyy HH:mm"));
	connect(period_, &QComboBox::currentIndexChanged, this, [this] {
		sinceEdit_->setVisible(isSince());
		apply();
	});
	connect(sinceEdit_, &QDateTimeEdit::dateTimeChanged, this, &SettingsDialog::applySoon);
	auto *periodRow = new QHBoxLayout;
	periodRow->addWidget(period_, 1);
	periodRow->addWidget(sinceEdit_, 1);

	language_ = new QComboBox;
	for (const char *lang : {"auto", "ru", "en", "uk"})
		language_->addItem(uiText(QByteArray("Language.").append(lang).constData()), QString::fromLatin1(lang));
	connect(language_, &QComboBox::currentIndexChanged, this, &SettingsDialog::apply);

	server_ = new QLineEdit;
	server_->setPlaceholderText(QString::fromLatin1(Config::kDefaultServer));
	connect(server_, &QLineEdit::textChanged, this, &SettingsDialog::applySoon);
	connect(server_, &QLineEdit::editingFinished, this, &SettingsDialog::apply);

	form_ = new QFormLayout;
	form_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	form_->addRow(uiText("Settings.Key"), keyRow);
	form_->addRow(QString(), keyHint_);
	form_->addRow(uiText("Settings.Realm"), realm_);
	form_->addRow(uiText("Settings.Period"), periodRow);
	form_->addRow(uiText("Settings.Language"), language_);
	form_->addRow(uiText("Settings.Server"), server_);

	// The server's address is for those who run their own.
	advanced_ = new QToolButton;
	advanced_->setText(uiText("Settings.Advanced"));
	advanced_->setCheckable(true);
	connect(advanced_, &QToolButton::toggled, this, [this](bool on) { form_->setRowVisible(server_, on); });
	form_->setRowVisible(server_, false);

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	// However the window is closed, a change still waiting for the timer is
	// applied.
	connect(this, &QDialog::finished, this, &SettingsDialog::apply);

	auto *version = mutedLabel(uiText("Prop.Version").arg(QString::fromUtf8(PLUGIN_VERSION)));
	auto *footer = new QHBoxLayout;
	footer->addWidget(advanced_);
	footer->addWidget(version, 1);
	footer->addWidget(buttons);

	// The window is as tall as what it shows.
	auto *content = new QWidget;
	content->setFixedWidth(480);
	auto *layout = new QVBoxLayout(content);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->addLayout(statusRow);
	layout->addWidget(line);
	layout->addLayout(form_);
	layout->addSpacing(8);
	layout->addLayout(footer);
	auto *outer = new QVBoxLayout(this);
	outer->addWidget(content);
	outer->setSizeConstraint(QLayout::SetFixedSize);

	if (Plugin *p = plugin()) {
		connect(p->client, &StatsClient::stateChanged, this, &SettingsDialog::updateStatus);
		connect(p->client, &StatsClient::dataChanged, this, &SettingsDialog::updateStatus);
	}
	loadConfig();
}

bool SettingsDialog::isSince() const
{
	return period_->currentData().toBool();
}

void SettingsDialog::loadConfig()
{
	Plugin *p = plugin();
	if (!p)
		return;
	const Config &c = p->client->config();
	loading_ = true;
	key_->setText(c.key);
	realm_->setCurrentIndex(std::max(0, realm_->findData(c.realm)));
	period_->setCurrentIndex(period_->findData(c.period == Config::Period::Since));
	sinceEdit_->setVisible(isSince());
	sinceEdit_->setDateTime(c.since.isValid() ? c.since.toLocalTime()
						  : QDateTime(QDate::currentDate(), QTime(0, 0)));
	language_->setCurrentIndex(std::max(0, language_->findData(c.language)));
	const bool ownServer = c.server != QLatin1String(Config::kDefaultServer);
	server_->setText(ownServer ? c.server : QString());
	if (ownServer)
		advanced_->setChecked(true);
	loading_ = false;
	applyTimer_->stop();
	updateKeyHint();
	updateStatus();
}

void SettingsDialog::applySoon()
{
	if (!loading_)
		applyTimer_->start();
}

void SettingsDialog::apply()
{
	Plugin *p = plugin();
	if (!p || loading_)
		return;
	applyTimer_->stop();
	const Config before = p->client->config();
	Config c = before;
	c.key = protocol::extractKey(key_->text());
	// A key still being typed is not tried; it is when it looks whole, or
	// when the field is left.
	if (!c.key.isEmpty() && !protocol::looksLikeKey(c.key) && key_->hasFocus())
		c.key = before.key;
	// Show what is actually used, but not under the cursor of someone typing.
	if (c.key != key_->text() && !key_->hasFocus()) {
		loading_ = true;
		key_->setText(c.key);
		loading_ = false;
	}
	c.realm = realm_->currentData().toString();
	c.period = isSince() ? Config::Period::Since : Config::Period::Today;
	c.since = sinceEdit_->dateTime();
	c.language = language_->currentData().toString();
	c.server = server_->text().trimmed().isEmpty() ? QString::fromLatin1(Config::kDefaultServer)
						       : server_->text().trimmed();
	const bool same = c.key == before.key && c.realm == before.realm && c.period == before.period &&
			  (c.period == Config::Period::Today || c.since == before.since) &&
			  c.language == before.language && c.server == before.server;
	if (same)
		return;
	c.save();
	p->client->setConfig(c);
	renderAllSources(); // the language may have changed
	updateStatus();
}

void SettingsDialog::updateKeyHint()
{
	const QString key = protocol::extractKey(key_->text());
	keyHint_->setText(uiText(key.isEmpty() ? "Settings.KeyHint" : "Settings.KeyFormat"));
	form_->setRowVisible(keyHint_, !protocol::looksLikeKey(key));
}

void SettingsDialog::updateStatus()
{
	Plugin *p = plugin();
	if (!p)
		return;
	const StatsClient &client = *p->client;
	status_->setText(connectionSummary());
	const char *color = "#e05555";
	switch (client.state()) {
	case StatsClient::State::Live:
		color = "#4caf50";
		break;
	case StatsClient::State::NoKey:
	case StatsClient::State::Connecting:
	case StatsClient::State::Loading:
	case StatsClient::State::Waiting:
		color = "#e0a030";
		break;
	default:
		break;
	}
	dot_->setStyleSheet(QStringLiteral("color: %1;").arg(QLatin1String(color)));

	QStringList lines;
	if (client.state() == StatsClient::State::Live || client.state() == StatsClient::State::Loading) {
		const int battles = static_cast<int>(client.session().totals().value(QStringLiteral("battles")));
		lines.append(
			uiText("Status.Summary")
				.arg(battles)
				.arg(QLocale().toString(client.periodStart().toLocalTime(), QLocale::ShortFormat)));
	}
	// The other accounts the "account" sources show.
	for (const AccountRef &ref : client.watched()) {
		if (ref.isOwn() || client.state() == StatsClient::State::NoKey)
			continue;
		const Feed *f = client.feed(ref);
		QString what;
		if (client.protocolVersion() < 2)
			what = uiText("Copy.Unsupported");
		else if (!f || f->status == Feed::Status::Waiting || f->status == Feed::Status::Loading)
			what = uiText("Copy.Waiting");
		else if (f->status == Feed::Status::Live)
			what = f->clanTag.isEmpty() ? f->nickname
						    : QStringLiteral("%1 [%2]").arg(f->nickname, f->clanTag);
		else if (f->status == Feed::Status::TooMany)
			what = uiText("Copy.TooMany").arg(client.maxExtraAccounts());
		else if (f->status == Feed::Status::Unknown)
			what = uiText("Copy.Unknown");
		else if (f->status == Feed::Status::RealmUnavailable)
			what = uiText("Copy.RealmUnavailable");
		else
			what = uiText("Copy.Failed").arg(f->error);
		lines.append(QStringLiteral("%1 (%2): %3").arg(ref.id).arg(ref.realm.toUpper(), what));
	}
	details_->setText(lines.join(QLatin1Char('\n')));
	details_->setVisible(!lines.isEmpty());
}

QString connectionSummary()
{
	Plugin *p = plugin();
	if (!p)
		return QString();
	const StatsClient &client = *p->client;
	switch (client.state()) {
	case StatsClient::State::NoKey:
		return uiText("Status.NoKey");
	case StatsClient::State::Connecting:
		return uiText("Status.Connecting");
	case StatsClient::State::Loading:
		return uiText("Status.Loading");
	case StatsClient::State::Live: {
		QString who = client.account().nickname;
		if (!client.account().clanTag.isEmpty())
			who += QStringLiteral(" [%1]").arg(client.account().clanTag);
		return uiText("Status.Live").arg(who);
	}
	case StatsClient::State::Waiting:
		return uiText("Status.Waiting").arg(client.lastError());
	case StatsClient::State::RealmUnavailable:
		return uiText("Status.RealmUnavailable");
	case StatsClient::State::TooManyConnections:
		return uiText("Status.TooManyConnections");
	case StatsClient::State::KeyInvalid:
		return uiText("Status.KeyInvalid");
	case StatsClient::State::KeyExpired:
		return uiText("Status.KeyExpired");
	case StatsClient::State::Outdated:
		return uiText("Status.Outdated");
	}
	return QString();
}

void openSettings()
{
	if (!g_dialog) {
		auto *parent = static_cast<QWidget *>(obs_frontend_get_main_window());
		g_dialog = new SettingsDialog(parent);
		g_dialog->setAttribute(Qt::WA_DeleteOnClose);
	} else {
		g_dialog->loadConfig();
	}
	g_dialog->show();
	g_dialog->raise();
	g_dialog->activateWindow();
}

} // namespace bss
