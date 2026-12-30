/****************************************************************************
 *
 * (c) 2009-2020 QGROUNDCONTROL PROJECT <http://www.qgroundcontrol.org>
 *
 * QGroundControl is licensed according to the terms in the file
 * COPYING.md in the root of the source code directory.
 *
 ****************************************************************************/


#include "JoystickManager.h"
#include "QGCApplication.h"
#include "AudioOutput.h"
#include "UASMessageHandler.h"
#include "Vehicle.h"

#include <QDebug>
#include <QQmlEngine>

#ifndef __mobile__
    #include "JoystickSDL.h"
    #define __sdljoystick__
#endif

#ifdef __android__
    #include "JoystickAndroid.h"
#endif

QGC_LOGGING_CATEGORY(JoystickManagerLog, "JoystickManagerLog")

const char * JoystickManager::_settingsGroup =              "JoystickManager";
const char * JoystickManager::_settingsKeyActiveJoystick =  "ActiveJoystick";

#ifdef __android__
namespace {

constexpr int lowBatteryPercentage = 15;

} // namespace
#endif

JoystickManager::JoystickManager(QGCApplication* app, QGCToolbox* toolbox)
    : QGCTool(app, toolbox)
    , _activeJoystick(nullptr)
    , _multiVehicleManager(nullptr)
{
#ifdef __android__
    connect(this, &JoystickManager::batteryUpdateReceived,
            this, &JoystickManager::_updateBatteryPercentage, Qt::QueuedConnection);
#endif
}

JoystickManager::~JoystickManager() {
#ifdef __android__
    JoystickAndroid::detachManager(this);
#endif
    QMap<QString, Joystick*>::iterator i;
    for (i = _name2JoystickMap.begin(); i != _name2JoystickMap.end(); ++i) {
        qCDebug(JoystickManagerLog) << "Releasing joystick:" << i.key();
        i.value()->stop();
        delete i.value();
    }
    qDebug() << "Done";
}

void JoystickManager::setToolbox(QGCToolbox *toolbox)
{
    QGCTool::setToolbox(toolbox);

    _multiVehicleManager = _toolbox->multiVehicleManager();

    QQmlEngine::setObjectOwnership(this, QQmlEngine::CppOwnership);
}

void JoystickManager::init() {
#ifdef __sdljoystick__
    if (!JoystickSDL::init()) {
        return;
    }
    _setActiveJoystickFromSettings();
#elif defined(__android__)
    if (!JoystickAndroid::init(this)) {
        return;
    }
    connect(this, &JoystickManager::updateAvailableJoysticksSignal, this, &JoystickManager::restartJoystickCheckTimer);
#endif
    connect(&_joystickCheckTimer, &QTimer::timeout, this, &JoystickManager::_updateAvailableJoysticks);
    _joystickCheckTimerCounter = 5;
    _joystickCheckTimer.start(1000);
}

void JoystickManager::_setActiveJoystickFromSettings(void)
{
    QMap<QString,Joystick*> newMap;

#ifdef __sdljoystick__
    // Get the latest joystick mapping
    newMap = JoystickSDL::discover(_multiVehicleManager);
#elif defined(__android__)
    newMap = JoystickAndroid::discover(_multiVehicleManager);
#endif

    if (_activeJoystick && !newMap.contains(_activeJoystick->name())) {
        qCDebug(JoystickManagerLog) << "Active joystick removed";
        setActiveJoystick(nullptr);
    }

    // Check to see if our current mapping contains any joysticks that are not in the new mapping
    // If so, those joysticks have been unplugged, and need to be cleaned up
    QMap<QString, Joystick*>::iterator i;
    for (i = _name2JoystickMap.begin(); i != _name2JoystickMap.end(); ++i) {
        if (!newMap.contains(i.key())) {
            qCDebug(JoystickManagerLog) << "Releasing joystick:" << i.key();
            i.value()->stopPolling();
            i.value()->wait(1000);
            i.value()->deleteLater();
        }
    }

    _name2JoystickMap = newMap;
    emit availableJoysticksChanged();

    if (!_name2JoystickMap.count()) {
        setActiveJoystick(nullptr);
        return;
    }

    QSettings settings;

    settings.beginGroup(_settingsGroup);
    QString name = settings.value(_settingsKeyActiveJoystick).toString();

    if (name.isEmpty()) {
        name = _name2JoystickMap.first()->name();
    }

    setActiveJoystick(_name2JoystickMap.value(name, _name2JoystickMap.first()));
    settings.setValue(_settingsKeyActiveJoystick, _activeJoystick->name());
}

Joystick* JoystickManager::activeJoystick(void)
{
    return _activeJoystick;
}

void JoystickManager::setActiveJoystick(Joystick* joystick)
{
    QSettings settings;

    if (joystick != nullptr && !_name2JoystickMap.contains(joystick->name())) {
        qCWarning(JoystickManagerLog) << "Set active not in map" << joystick->name();
        return;
    }

    if (_activeJoystick == joystick) {
        return;
    }

    if (_activeJoystick) {
        _activeJoystick->stopPolling();
    }

    _activeJoystick = joystick;
#ifdef __sdljoystick__
    _sdlBatteryWarning = BatteryWarning::NoWarning;
#endif

    if (_activeJoystick != nullptr) {
        qCDebug(JoystickManagerLog) << "Set active:" << _activeJoystick->name();

        settings.beginGroup(_settingsGroup);
        settings.setValue(_settingsKeyActiveJoystick, _activeJoystick->name());
    }

    emit activeJoystickChanged(_activeJoystick);
    emit activeJoystickNameChanged(_activeJoystick?_activeJoystick->name():"");
}

QVariantList JoystickManager::joysticks(void)
{
    QVariantList list;

    for (const QString &name: _name2JoystickMap.keys()) {
        list += QVariant::fromValue(_name2JoystickMap[name]);
    }

    return list;
}

QStringList JoystickManager::joystickNames(void)
{
    return _name2JoystickMap.keys();
}

QString JoystickManager::activeJoystickName(void)
{
    return _activeJoystick ? _activeJoystick->name() : QString();
}

bool JoystickManager::setActiveJoystickName(const QString& name)
{
    if (_name2JoystickMap.contains(name)) {
        setActiveJoystick(_name2JoystickMap[name]);
        return true;
    } else {
        qCWarning(JoystickManagerLog) << "Set active not in map" << name;
        return false;
    }
}

/*
 * TODO: move this to the right place: JoystickSDL.cc and JoystickAndroid.cc respectively and call through Joystick.cc
 */
void JoystickManager::_updateAvailableJoysticks()
{
#ifdef __sdljoystick__
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        switch(event.type) {
        case SDL_QUIT:
            qCDebug(JoystickManagerLog) << "SDL ERROR:" << SDL_GetError();
            break;
        case SDL_JOYDEVICEADDED:
            qCDebug(JoystickManagerLog) << "Joystick added:" << event.jdevice.which;
            _setActiveJoystickFromSettings();
            break;
        case SDL_JOYDEVICEREMOVED:
            qCDebug(JoystickManagerLog) << "Joystick removed:" << event.jdevice.which;
            _setActiveJoystickFromSettings();
            break;
        default:
            break;
        }
    }
    _updateSDLBattery();
#elif defined(__android__)
    _joystickCheckTimerCounter--;
    _setActiveJoystickFromSettings();
    if (_joystickCheckTimerCounter <= 0) {
        _joystickCheckTimer.stop();
    }
#endif
}

#ifdef __sdljoystick__

void JoystickManager::_updateSDLBattery()
{
    if (!_activeJoystick) {
        return;
    }

    const auto* joystick = static_cast<const JoystickSDL*>(_activeJoystick);
    switch (joystick->_batteryPowerLevel.load()) {
    case SDL_JOYSTICK_POWER_MEDIUM:
    case SDL_JOYSTICK_POWER_FULL:
        _sdlBatteryWarning = BatteryWarning::NoWarning;
        break;
    case SDL_JOYSTICK_POWER_LOW:
        if (_sdlBatteryWarning == BatteryWarning::NoWarning) {
            _sdlBatteryWarning = BatteryWarning::Low;
            const QString message = tr("Controller battery low");
            _announceBattery(message, message);
        }
        break;
    case SDL_JOYSTICK_POWER_EMPTY:
        if (_sdlBatteryWarning != BatteryWarning::Critical) {
            _sdlBatteryWarning = BatteryWarning::Critical;
            const QString message = tr("Controller battery critical");
            _announceBattery(message, message);
        }
        break;
    default:
        // An unavailable reading does not clear a warning already given.
        break;
    }
}

#elif defined(__android__)

void JoystickManager::_updateBatteryPercentage(int percentage)
{
    if (percentage < 0
        || percentage > 100
        || _batteryPercentage == percentage) {
        return;
    }

    const int previousPercentage = _batteryPercentage;
    _batteryPercentage = percentage;
    emit batteryPercentageChanged(percentage);

    if (percentage <= lowBatteryPercentage && percentage < previousPercentage) {
        _announceBattery(tr("Controller battery %1%").arg(percentage),
                         tr("Controller battery %1 percent").arg(percentage));
    }
}

#endif

void JoystickManager::_announceBattery(const QString& logMessage, const QString& spokenMessage)
{
    qInfo().noquote() << logMessage;
    if (Vehicle* vehicle = _multiVehicleManager->activeVehicle()) {
        _toolbox->uasMessageHandler()->handleTextMessage(
            vehicle->id(), vehicle->defaultComponentId(), MAV_SEVERITY_INFO, logMessage.toHtmlEscaped(), {});
    }
    _toolbox->audioOutput()->say(spokenMessage);
}

void JoystickManager::restartJoystickCheckTimer()
{
    _joystickCheckTimerCounter = 5;
    _joystickCheckTimer.start(1000);
}
