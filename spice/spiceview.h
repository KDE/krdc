/*
    SPDX-FileCopyrightText: 2024 KRDC Contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef SPICEVIEW_H
#define SPICEVIEW_H

#include "remoteview.h"

class SpiceConnection;

class SpiceView : public RemoteView
{
    Q_OBJECT

public:
    explicit SpiceView(SpiceConnection *connection, QWidget *parent = nullptr);

    void enableScaling(bool scale) override;
    void showLocalCursor(LocalCursorState state) override;
    void scaleResize(int w, int h) override;
    void updateConfiguration() override;

protected:
    void handleDevicePixelRatioChange() override;
    void handleFramebufferResized() override;
    QSize availableSize() const override;

private:
    // Sets the factors for the zoom while not scaling
    void applyZoomFactors();

    SpiceConnection *const m_spiceConnection;
    // The first frame always sizes the window
    bool m_firstFrame = true;
};

#endif // SPICEVIEW_H
