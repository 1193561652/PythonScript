#pragma once

// SPDX-License-Identifier: GPL-2.0-or-later

#include "PluginInterface.h"

#include <QString>
#include <functional>
#include <memory>

namespace PythonScriptQt {

class EmbeddedPythonEngine
{
public:
    using ConsoleWriter = std::function<void(const QString&)>;
    using ConsoleControl = std::function<void(const QString&)>;

    EmbeddedPythonEngine();
    ~EmbeddedPythonEngine();

    bool initialize(const NppPluginHostInfo* host,
                    const QString& pluginHome,
                    const QString& configDirectory,
                    ConsoleWriter writer,
                    ConsoleControl consoleControl = {},
                    QString* errorMessage = nullptr);
    bool executeFile(const QString& path, QString* errorMessage = nullptr);
    void requestStop();
    void notify(const NppPluginNotification& notification);
    void shutdown();
    bool isInitialized() const;
    bool isRunning() const;

private:
    class Private;
    std::unique_ptr<Private> _private;
};

} // namespace PythonScriptQt
