#pragma once

// Tools → Blitz Session Stats: the key, the realm, the period, the overlay
// language, and what the connection is doing right now.

#include <QDialog>

class QComboBox;
class QDateTimeEdit;
class QFormLayout;
class QLabel;
class QLineEdit;
class QTimer;
class QToolButton;

namespace bss {

class SettingsDialog : public QDialog {
	Q_OBJECT

public:
	explicit SettingsDialog(QWidget *parent);

	void loadConfig();

private:
	// Every change applies at once — there is no Save: a key pasted is the key
	// used. Typing is waited out briefly, so a key is not tried half-typed.
	void apply();
	void applySoon();
	void updateStatus();
	void updateKeyHint();
	bool isSince() const;

	QLabel *dot_;
	QLabel *status_;
	QLabel *details_;
	QFormLayout *form_;
	QLineEdit *key_;
	QLabel *keyHint_;
	QComboBox *realm_;
	QComboBox *period_;
	QDateTimeEdit *sinceEdit_;
	QComboBox *language_;
	QToolButton *advanced_;
	QLineEdit *server_;
	QTimer *applyTimer_;
	bool loading_ = false;
};

} // namespace bss
