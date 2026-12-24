#include "ranges-dialog.h"

#include "muted-label.h"
#include "plugin.h"

#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>
#include <limits>

namespace bss {

namespace {

constexpr double kUnbounded = -std::numeric_limits<double>::infinity();

// A button that shows its colour and picks a new one.
void paintSwatch(QPushButton *button, const QColor &color)
{
	button->setProperty("color", color);
	QString text = color.name().toUpper();
	if (color.alpha() < 255)
		text += QStringLiteral(" · %1 %").arg(std::lround(color.alphaF() * 100));
	button->setText(text);
	button->setStyleSheet(
		QStringLiteral("QPushButton { background: %1; color: %2; }")
			.arg(color.name(), color.lightness() > 140 ? QStringLiteral("#000") : QStringLiteral("#fff")));
}

QColor swatchColor(const QPushButton *button)
{
	return button->property("color").value<QColor>();
}

} // namespace

RangesDialog::RangesDialog(const QList<ColumnInfo> &columns, const QString &selected, QWidget *parent)
	: QDialog(parent),
	  columns_(columns)
{
	setWindowTitle(uiText("Ranges.Title"));

	picker_ = new QComboBox;
	for (const ColumnInfo &c : columns_)
		picker_->addItem(c.label, c.id);
	hint_ = mutedLabel();

	auto *rowsBox = new QWidget;
	rows_ = new QVBoxLayout(rowsBox);
	rows_->setContentsMargins(0, 0, 0, 0);

	add_ = new QPushButton(uiText("Ranges.Add"));
	connect(add_, &QPushButton::clicked, this, &RangesDialog::addCondition);
	preset_ = new QPushButton;
	connect(preset_, &QPushButton::clicked, this, [this] {
		columns_[shown_].ranges = columns_[shown_].preset;
		rebuild();
	});
	auto *defaults = new QPushButton(uiText("Ranges.Defaults"));
	connect(defaults, &QPushButton::clicked, this, [this] {
		ColumnInfo &c = columns_[shown_];
		c.color = c.defaultColor;
		c.ranges = c.defaults;
		rebuild();
	});
	auto *actions = new QHBoxLayout;
	actions->addWidget(add_);
	actions->addWidget(preset_);
	actions->addStretch(1);
	actions->addWidget(defaults);

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	connect(buttons, &QDialogButtonBox::accepted, this, [this] {
		harvest();
		accept();
	});
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

	// The window is as tall as the conditions need.
	auto *content = new QWidget;
	content->setFixedWidth(440);
	auto *layout = new QVBoxLayout(content);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->addWidget(picker_);
	layout->addWidget(hint_);
	layout->addWidget(rowsBox);
	layout->addLayout(actions);
	layout->addSpacing(8);
	layout->addWidget(buttons);
	auto *outer = new QVBoxLayout(this);
	outer->addWidget(content);
	outer->setSizeConstraint(QLayout::SetFixedSize);

	connect(picker_, &QComboBox::currentIndexChanged, this, &RangesDialog::showColumn);
	const int start = std::max(0, picker_->findData(selected));
	picker_->setCurrentIndex(start);
	showColumn(start);
}

void RangesDialog::showColumn(int index)
{
	if (index < 0 || index >= columns_.size() || index == shown_)
		return;
	harvest();
	shown_ = index;
	const ColumnInfo &c = columns_[index];
	add_->setVisible(c.byValue);
	preset_->setText(c.presetLabel);
	preset_->setVisible(!c.preset.isEmpty());
	rebuild();
}

// Reads the rows on screen back into the figure they belong to. One row is
// the colour of every value, so no conditions.
void RangesDialog::harvest()
{
	if (shown_ < 0)
		return;
	ColumnInfo &c = columns_[shown_];
	QList<ValueRange> ranges;
	QColor last;
	for (int i = 0; i < rows_->count(); ++i) {
		QWidget *row = rows_->itemAt(i)->widget();
		last = swatchColor(row->findChild<QPushButton *>());
		ranges.append({i == 0 ? kUnbounded : row->findChild<QDoubleSpinBox *>()->value(), last.name()});
	}
	if (ranges.size() > 1) {
		c.ranges = parseRanges(formatRanges(ranges)); // sorted
	} else if (ranges.size() == 1 && ranges != c.ranges) {
		c.ranges.clear();
		c.color = last;
	}
}

void RangesDialog::rebuild()
{
	while (QLayoutItem *item = rows_->takeAt(0)) {
		// A row's own button may be what got us here.
		item->widget()->hide();
		item->widget()->deleteLater();
		delete item;
	}
	const ColumnInfo &c = columns_[shown_];
	if (c.ranges.isEmpty())
		addRow(kUnbounded, c.color, true, true);
	for (qsizetype i = 0; i < c.ranges.size(); ++i)
		addRow(c.ranges[i].from, QColor(c.ranges[i].color), i == 0, c.ranges.size() == 1);
	hint_->setText(uiText(!c.byValue ? "Ranges.HintText" : c.ranges.size() > 1 ? "Ranges.Hint" : "Ranges.None"));
	updateLabels();
}

void RangesDialog::addCondition()
{
	harvest();
	ColumnInfo &c = columns_[shown_];
	if (c.ranges.isEmpty())
		c.ranges.append({kUnbounded, c.color.name()});
	const double last = c.ranges.last().from;
	c.ranges.append({std::isinf(last) ? c.firstFrom : last + c.step, QStringLiteral("#ffffff")});
	rebuild();
}

// The first row has no threshold of its own: it ends where the next begins.
void RangesDialog::updateLabels()
{
	if (rows_->count() == 0)
		return;
	auto *label = rows_->itemAt(0)->widget()->findChild<QLabel *>();
	if (rows_->count() == 1) {
		label->setText(uiText("Ranges.Any"));
		return;
	}
	const auto *next = rows_->itemAt(1)->widget()->findChild<QDoubleSpinBox *>();
	label->setText(uiText("Ranges.Below").arg(next->text()));
}

void RangesDialog::addRow(double from, const QColor &color, bool first, bool only)
{
	const ColumnInfo &c = columns_[shown_];
	auto *row = new QWidget;
	auto *h = new QHBoxLayout(row);
	h->setContentsMargins(0, 0, 0, 0);

	auto *label = new QLabel(uiText("Ranges.From"));
	h->addWidget(label);
	if (first) {
		h->addStretch(1);
	} else {
		auto *spin = new QDoubleSpinBox;
		spin->setRange(-1e9, 1e9);
		spin->setDecimals(std::max(0, c.decimals));
		spin->setSuffix(c.suffix.isEmpty() ? QString() : QStringLiteral(" ") + c.suffix);
		spin->setValue(from);
		connect(spin, &QDoubleSpinBox::valueChanged, this, &RangesDialog::updateLabels);
		h->addWidget(spin, 1);
	}

	auto *swatch = new QPushButton;
	swatch->setMinimumWidth(130);
	paintSwatch(swatch, color);
	connect(swatch, &QPushButton::clicked, this, [this, swatch, only] {
		const QColor picked = QColorDialog::getColor(swatchColor(swatch), this, uiText("Ranges.Title"),
							     only ? QColorDialog::ShowAlphaChannel
								  : QColorDialog::ColorDialogOptions());
		if (picked.isValid())
			paintSwatch(swatch, picked);
	});
	h->addWidget(swatch);

	if (!only) {
		auto *remove = new QToolButton;
		remove->setText(QStringLiteral("✕"));
		remove->setToolTip(uiText("Ranges.Remove"));
		connect(remove, &QToolButton::clicked, this, [this, row] {
			rows_->removeWidget(row);
			row->hide();
			row->deleteLater();
			harvest();
			rebuild();
		});
		h->addWidget(remove);
	}
	rows_->addWidget(row);
}

} // namespace bss
