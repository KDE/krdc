/*
    SPDX-FileCopyrightText: 2026 Tony Murray <murraytony@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef RDPERROR_H
#define RDPERROR_H

#include "connectionerror.h"

class RdpHostSettings;

/** What the error codes of FreeRDP, FREERDP_ERROR_*, mean to the user. */
namespace RdpError
{
/** Whether the user name or password was wrong or missing. */
bool isLoginRejected(unsigned int error);

/** Whether the account may not log in. A gateway also reports a wrong password this way. */
bool isAccountRefused(unsigned int error);

/**
 * Describes @p error to the user.
 *
 * @param currentStage RemoteConnection::stageForCurrentStatus(), as some errors mean something else
 *                     once connected
 */
ConnectionError describe(unsigned int error, ConnectionError::Stage currentStage, const QString &user, const QString &host, const RdpHostSettings &settings);
}

#endif
