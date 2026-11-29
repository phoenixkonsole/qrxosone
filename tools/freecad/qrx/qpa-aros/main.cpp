// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include <qpa/qplatformintegrationplugin.h>
#include "qarosintegration.h"

QT_BEGIN_NAMESPACE

using namespace Qt::StringLiterals;

class QArosIntegrationPlugin : public QPlatformIntegrationPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QPlatformIntegrationFactoryInterface_iid FILE "aros.json")
public:
    QPlatformIntegration *create(const QString &system, const QStringList &paramList) override
    {
        if (!system.compare("aros"_L1, Qt::CaseInsensitive))
            return new QArosIntegration(paramList);
        return nullptr;
    }
};

QT_END_NAMESPACE

#include "main.moc"
