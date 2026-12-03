#pragma once
#include <QString>
#include <optional>
#include <string>

class QWidget;
struct Device;

std::optional<std::string> PromptPairing(QWidget* parent, const QString& heading,
                                        const QString& detail, const QString& action);
std::optional<std::string> RememberedPairing(QWidget* parent, const Device& device);
void ForgetPairing(const Device& device);
