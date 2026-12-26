// Sizes and names as the Qt shell shows them.
#pragma once

#include "wtng/human_units.hpp"

#include <QDateTime>
#include <QString>
#include <filesystem>
#include <string_view>

inline QString human_bytes(quint64 bytes) {
    char text[64];
    wtng::util::format_bytes(text, sizeof text, bytes);
    return QString::fromUtf8(text);
}
inline QString signed_bytes(qint64 bytes) {
    return (bytes < 0 ? QString(QChar(0x2212)) : QString("+")) + human_bytes(bytes < 0 ? 0 - quint64(bytes) : quint64(bytes));
}
// With the separators of this system: a snapshot may keep the other ones, and Explorer does not take them.
inline QString shown_path(std::filesystem::path path) { return QString::fromStdU16String(path.make_preferred().u16string()); }
void show_in_file_manager(const std::filesystem::path&);
inline const char* show_in_file_manager_text() {
#if defined(_WIN32)
    return "Show in Explorer";
#elif defined(__APPLE__)
    return "Show in Finder";
#else
    return "Show in File Manager";
#endif
}
// Moving to the trash works and is tested, but is not offered until the scans and the reasons they give are proven.
inline constexpr bool kOfferTrash = false;
inline const char* trash_name() {
#if defined(_WIN32)
    return "Recycle Bin";
#else
    return "Trash";
#endif
}
inline QString date_text(qint64 seconds) {     // empty if not known
    return seconds > 0 ? QDateTime::fromSecsSinceEpoch(seconds).toString("yyyy-MM-dd hh:mm") : QString();
}
inline QString ago_text(qint64 seconds) {      // empty if not known
    if (seconds <= 0) return {};
    const qint64 days = QDateTime::fromSecsSinceEpoch(seconds).date().daysTo(QDate::currentDate());
    if (days <= 0) return "today";
    if (days == 1) return "yesterday";
    if (days < 60) return QString("%1 days ago").arg(days);
    if (days < 730) return QString("%1 months ago").arg(days / 30);
    return QString("%1 years ago").arg(days / 365);
}
// For a tooltip with names in it: Qt takes text for HTML if it looks so, and a file may be called <b>.
inline QString plain_tip(const QString& text) {
    return text.isEmpty() ? text : "<p style='white-space:pre'>" + text.toHtmlEscaped() + "</p>";
}
inline QString to_text(std::string_view utf8) { return QString::fromUtf8(utf8.data(), qsizetype(utf8.size())); }
