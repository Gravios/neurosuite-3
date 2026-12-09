#include "prefrealignment.h"

PrefRealignment::PrefRealignment(QWidget* parent)
    : PrefRealignmentLayout(parent)
{
    // The channel count is that of the noise / artifact alignment: only with it on.
    realignNoiseTopChannelsSpinBox->setEnabled(realignNoiseArtifactCheckBox->isChecked());
    connect(realignNoiseArtifactCheckBox, &QCheckBox::toggled,
            realignNoiseTopChannelsSpinBox, &QWidget::setEnabled);
}
