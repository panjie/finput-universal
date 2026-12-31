#pragma once
#include <QPainter>
#include <QRectF>
#include <QString>
#include <string>

namespace finput::ui {

enum class SeasonalEffect { None, Sakura, Firefly, Ginkgo, Christmas };

SeasonalEffect resolveSeasonalEffect(const std::string &effectId, int effectSeed);
const char *seasonalEffectId(SeasonalEffect effect);
QString seasonalEffectLabel(SeasonalEffect effect, bool japanese);

void paintSeasonalEffect(QPainter &p, const QRectF &cardRect,
                         qreal cornerRadius, SeasonalEffect effect, bool dark,
                         double timeSec);

} // namespace finput::ui
