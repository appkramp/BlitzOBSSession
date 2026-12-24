#pragma once

// "Colours of the values…": the colour of every figure an overlay shows — one
// for all its values, or by conditions: below 45 % red, from 45 % grey, and so
// on. Opened from a source's properties; edits one figure at a time.

#include "core/layout.h"

#include <QColor>
#include <QDialog>

class QComboBox;
class QLabel;
class QPushButton;
class QVBoxLayout;

namespace bss {

class RangesDialog : public QDialog {
	Q_OBJECT

public:
	struct ColumnInfo {
		QString id;
		QString label;
		// Its colour when no conditions are set.
		QColor color;
		QColor defaultColor;
		// Whether it is a number, which can have them.
		bool byValue = false;
		QList<ValueRange> ranges;
		QList<ValueRange> defaults;
		int decimals = 0;
		QString suffix;
		// The first threshold suggested, and how far apart the next are.
		double firstFrom = 45;
		double step = 5;
		// Conditions to fill in with one button; none when empty.
		QList<ValueRange> preset;
		QString presetLabel;
	};

	RangesDialog(const QList<ColumnInfo> &columns, const QString &selected, QWidget *parent);

	// The same columns in the same order, with the colours chosen.
	const QList<ColumnInfo> &columns() const { return columns_; }

private:
	void showColumn(int index);
	void harvest();
	void rebuild();
	void addRow(double from, const QColor &color, bool first, bool only);
	void updateLabels();
	void addCondition();

	QList<ColumnInfo> columns_;
	int shown_ = -1;
	QComboBox *picker_;
	QLabel *hint_;
	QVBoxLayout *rows_;
	QPushButton *add_;
	QPushButton *preset_;
};

} // namespace bss
