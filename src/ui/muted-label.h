#pragma once

// A line of explanation, dimmer than the rest in OBS's own themes.

#include <QLabel>
#include <QString>

namespace bss {

inline QLabel *mutedLabel(const QString &text = QString())
{
	auto *label = new QLabel(text);
	label->setWordWrap(true);
	label->setProperty("class", "text-muted");
	return label;
}

} // namespace bss
