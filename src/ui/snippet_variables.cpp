#include "anvil/ui/snippet_variables.hpp"

#include <QLocale>
#include <QRandomGenerator>
#include <QTimeZone>
#include <QUuid>
#include <array>
#include <cstdlib>

namespace anvil::ui {

std::map<std::string, std::string, std::less<>> snippet_time(const QDateTime& date) {
    std::map<std::string, std::string, std::less<>> result;
    const std::array<std::pair<const char*, const char*>, 12> formats = {{
        {"CURRENT_YEAR", "yyyy"},
        {"CURRENT_YEAR_SHORT", "yy"},
        {"CURRENT_MONTH", "MM"},
        {"CURRENT_DATE", "dd"},
        {"CURRENT_HOUR", "HH"},
        {"CURRENT_MINUTE", "mm"},
        {"CURRENT_SECOND", "ss"},
        {"CURRENT_MILLISECOND", "zzz"},
        {"CURRENT_DAY_NAME", "dddd"},
        {"CURRENT_DAY_NAME_SHORT", "ddd"},
        {"CURRENT_MONTH_NAME", "MMMM"},
        {"CURRENT_MONTH_NAME_SHORT", "MMM"},
    }};
    for (const auto& [name, format] : formats) {
        result.emplace(name,
                       QLocale::c().toString(date, QString::fromLatin1(format)).toStdString());
    }
    result.emplace("CURRENT_SECONDS_UNIX", std::to_string(date.toSecsSinceEpoch()));
    result.emplace("CURRENT_MILLISECONDS_UNIX", std::to_string(date.toMSecsSinceEpoch()));
    const int offset = date.offsetFromUtc() / 60;
    const QString zone = QStringLiteral("%1%2:%3")
                             .arg(offset < 0 ? QLatin1Char('-') : QLatin1Char('+'))
                             .arg(std::abs(offset) / 60, 2, 10, QLatin1Char('0'))
                             .arg(std::abs(offset) % 60, 2, 10, QLatin1Char('0'));
    result.emplace("CURRENT_TIMEZONE_OFFSET", zone.toStdString());
    const QByteArray id = date.timeZone().id();
    const bool utc = id == "Etc/UTC" || id == "Etc/GMT" || id == "GMT" || id == "UCT" ||
                     id == "Etc/UCT" || id == "Universal" || id == "Etc/Universal" ||
                     id == "Zulu" || id == "Etc/Zulu";
    result.emplace("CURRENT_TIMEZONE_NAME", utc ? "UTC" : id.toStdString());
    return result;
}

std::string snippet_random(std::string_view name) {
    if (name == "UUID") {
        return QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    }
    const bool hex = name == "RANDOM_HEX";
    const quint32 value = QRandomGenerator::global()->bounded(hex ? 0x1000000U : 1000000U);
    return QString::number(value, hex ? 16 : 10).rightJustified(6, QLatin1Char('0')).toStdString();
}

} // namespace anvil::ui
