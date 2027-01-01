#pragma once
#include "SeasonalEffect.hpp"
#include "Theme.hpp"
#include "ThemePlugin.hpp"
#include <QCheckBox>
#include <QElapsedTimer>
#include <QFrame>
#include <QPushButton>
#include <QTimer>
#include <QWidget>
#include <vector>

class QLabel;
class QVariantAnimation;

namespace finput::ui {

enum class IconKind {
  None,
  Keyboard,
  Sun,
  Moon,
  Monitor,
  WindowGrid,
  Microphone,
  PaperDoc,
  ListLines,
  Equalizer,
  DocPlus,
  Shuffle,
  Ban,
  Sakura,
  Firefly,
  Ginkgo,
  Snowflake,
  Folder,
  Download,
  Refresh,
  Trash,
};

void drawVectorIcon(QPainter &p, IconKind kind, const QRectF &box,
                    const QColor &color, qreal strokeWidth = 1.45);
QIcon makeVectorIcon(IconKind kind, const QColor &color, int size = 14,
                     qreal strokeWidth = 1.45);

// 18x18 radio ring matching Windows Settings.xaml VoiceRadioButton.
class VoiceRadioButton final : public QPushButton {
  Q_OBJECT
  Palette pal;
  bool installed = false;
  bool active = false;

public:
  explicit VoiceRadioButton(QWidget *parent = nullptr);
  void setModelState(bool isInstalled, bool isActive);
  void setPaletteColors(const Palette &p);
  QSize sizeHint() const override { return {18, 18}; }
  QSize minimumSizeHint() const override { return {18, 18}; }

protected:
  void paintEvent(QPaintEvent *) override;
};

class BrandLogoWidget final : public QWidget {
  Q_OBJECT
  QColor fillColor;

public:
  explicit BrandLogoWidget(QWidget *parent = nullptr);
  void setColor(const QColor &c);

protected:
  void paintEvent(QPaintEvent *) override;
};

class NavRailButton final : public QPushButton {
  Q_OBJECT
  IconKind iconKind;
  Palette pal;
  bool active = false;
  bool hovered = false;

public:
  NavRailButton(IconKind icon, const QString &label, QWidget *parent = nullptr);
  void setActive(bool on);
  void setPaletteColors(const Palette &p);

protected:
  void enterEvent(QEnterEvent *) override;
  void leaveEvent(QEvent *) override;
  void paintEvent(QPaintEvent *) override;
};

// Exact 38x22 rounded toggle switch matching Windows Settings.xaml CheckBox template.
class ToggleSwitch final : public QCheckBox {
  Q_OBJECT
  Palette pal;
  qreal knobPos = 0.0;
  QVariantAnimation *anim = nullptr;

public:
  explicit ToggleSwitch(QWidget *parent = nullptr);
  void setPaletteColors(const Palette &p);
  QSize sizeHint() const override { return {38, 22}; }
  QSize minimumSizeHint() const override { return {38, 22}; }

protected:
  void paintEvent(QPaintEvent *) override;
  bool hitButton(const QPoint &pos) const override { return rect().contains(pos); }
};

struct PillOption {
  QString id;
  QString text;
  QString tooltip;
  IconKind icon = IconKind::None;
  QColor swatchLight;
  QColor swatchDark;
  bool isSwatch = false;
  bool enabled = true;
  std::vector<QColor> swatchLightStops;
  std::vector<QColor> swatchDarkStops;
};

// Exact rounded PillSegments control (18px radius track, 34x28 pill items).
class PillSegmentGroup final : public QWidget {
  Q_OBJECT
  Palette pal;
  std::vector<PillOption> options;
  QString selectedId;
  int hoveredIdx = -1;

public:
  explicit PillSegmentGroup(QWidget *parent = nullptr);
  void setOptions(std::vector<PillOption> opts);
  void setOptionTooltip(const QString &id, const QString &tip);
  void setOptionEnabled(const QString &id, bool enabled);
  bool isOptionEnabled(const QString &id) const;
  void setSelectedId(const QString &id);
  QString currentId() const { return selectedId; }
  void setPaletteColors(const Palette &p);
  QSize sizeHint() const override;

signals:
  void activated(const QString &id);

protected:
  void paintEvent(QPaintEvent *) override;
  void mouseMoveEvent(QMouseEvent *) override;
  void leaveEvent(QEvent *) override;
  void mousePressEvent(QMouseEvent *) override;

private:
  int itemWidth(int idx) const;
  int hitIndex(const QPoint &pt) const;
  QRect itemRect(int idx) const;
};

// Exact Segments control (7px radius track, Accent active button).
class SegmentGroup final : public QWidget {
  Q_OBJECT
  Palette pal;
  std::vector<std::pair<int, QString>> items;
  std::vector<bool> itemEnabled;
  int currentVal = 0;
  int hoveredIdx = -1;

public:
  explicit SegmentGroup(QWidget *parent = nullptr);
  void setItems(std::vector<std::pair<int, QString>> list);
  void setItemEnabled(int value, bool enabled);
  bool isItemEnabled(int value) const;
  void setCurrentValue(int value);
  int currentValue() const { return currentVal; }
  void setPaletteColors(const Palette &p);
  QSize sizeHint() const override;

signals:
  void valueChanged(int value);

protected:
  void paintEvent(QPaintEvent *) override;
  void mouseMoveEvent(QMouseEvent *) override;
  void leaveEvent(QEvent *) override;
  void mousePressEvent(QMouseEvent *) override;

private:
  int hitIndex(const QPoint &pt) const;
  QRect itemRect(int idx) const;
};

// Exact dotted-grid Candidate Window preview stage from Settings.xaml.
class CandidatePreviewWidget final : public QWidget {
  Q_OBJECT
  Palette pal;
  QString fontFamily = "Noto Sans CJK SC Light";
  int fontSizePt = 12;
  bool horizontal = true;
  int lines = 1;
  int pageSize = 7;
  SeasonalEffect effect = SeasonalEffect::None;
  ThemeRuntime *themeRuntime = nullptr;
  QTimer animTimer;
  QElapsedTimer animClock;

public:
  explicit CandidatePreviewWidget(QWidget *parent = nullptr);
  void setPaletteColors(const Palette &p);
  void setPreviewOptions(const QString &font, int sizePt, bool horiz,
                         int lineCount, int perLine,
                         SeasonalEffect fx = SeasonalEffect::None,
                         ThemeRuntime *runtime = nullptr);
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override { return {360, 176}; }

protected:
  void paintEvent(QPaintEvent *) override;
};

// Exact dark A4 stationery preview from Settings.xaml ImmersivePage.
class ImmersivePreviewWidget final : public QWidget {
  Q_OBJECT
  QString fontFamily = "Noto Serif CJK SC";
  int fontSizePt = 22;
  QString stampText = "信 笺";
  QString sampleText;

public:
  explicit ImmersivePreviewWidget(QWidget *parent = nullptr);
  void setPreviewOptions(const QString &font, int sizePt,
                         const QString &stamp, const QString &sample);
  QSize sizeHint() const override { return {460, 188}; }
  QSize minimumSizeHint() const override { return {360, 176}; }

protected:
  void paintEvent(QPaintEvent *) override;
};

} // namespace finput::ui
