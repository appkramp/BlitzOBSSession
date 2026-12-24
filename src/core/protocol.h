#pragma once

// The server's docs/overlay.md, as data: building the client's messages and
// reading the server's. No I/O here.

#include "rating.h"
#include "session.h"

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

namespace bss::protocol {

// Protocol 2: one key streams several accounts, one subscription per
// (account, realm, mode). The server still speaks 1 to older plugins.
constexpr int kVersion = 2;

QByteArray hello(const QString &key, const QString &client, int version = kVersion);
// `accountId` 0 is the key's own account. `rating` asks for rating battles
// instead of regular ones: only of a server whose welcome lists that mode, an
// older one would take it for a regular subscription.
QByteArray subscribe(qint64 accountId, const QString &realm, const QDateTime &since, qint64 afterId,
		     bool rating = false);
QByteArray unsubscribe(qint64 accountId, const QString &realm, bool rating = false);
QByteArray ping();

struct Account {
	qint64 accountId = 0;
	QString nickname;
	QString clanTag;
	QStringList realms;
};

struct Message {
	enum class Type { Unknown, Welcome, Subscribed, Unsubscribed, History, Battles, Rating, Account, Error, Pong };

	Type type = Type::Unknown;
	Account account;             // welcome, account
	int maxExtraAccounts = 0;    // welcome
	QStringList serverRealms;    // welcome: the realms the server collects
	bool ratingMode = false;     // welcome: the server has rating battles
	bool rating = false;         // about a rating subscription, not a regular one
	RatingStanding standing;     // rating
	qint64 accountId = 0;        // subscribed, unsubscribed, history, battles, error about a subscription
	QString realm;               // the same, and history, battles
	QString nickname;            // subscribed
	QString clanTag;             // subscribed
	bool collecting = false;     // subscribed
	bool hasReading = true;      // subscribed: false for an account the server only began to collect
	QList<BattleRecord> battles; // history, battles
	bool hasMore = false;        // history
	QString errorCode;           // error
	QString errorMessage;        // error
	bool fatal = false;          // error
	int retryAfter = 0;          // error, seconds
};

// False when the text is not a JSON object with a `type`.
bool parse(const QByteArray &text, Message &out);

// Keys are `ovk_` and 32–64 characters of [A-Za-z0-9_-]. Only a hint for the
// settings form; the server decides validity.
bool looksLikeKey(const QString &key);

// The key in what the streamer pasted: copied from a web page or a messenger
// it can come with quotes, words around it, or invisible characters (a
// zero-width space) that trimming does not remove. Text with no key in it
// comes back trimmed.
QString extractKey(const QString &pasted);

// Delay before reconnect attempt `attempt` (0-based): 1, 2, 4 … 60 seconds,
// with up to 20% jitter so a server restart is not met by every client at once.
int reconnectDelayMs(int attempt, double jitter01);

// The start of "today" as the streamer's clock sees it, at `now`.
QDateTime startOfLocalDay(const QDateTime &now);

} // namespace bss::protocol
