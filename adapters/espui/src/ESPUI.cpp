/* SPDX-License-Identifier: MIT
 * Copyright (c) 2017 Lukas Bachschwell (s00500)
 * ESPUI 2.2.4 (https://github.com/s00500/ESPUI, tag 2.2.4, commit 356d5b1), src/ESPUI.cpp; the MIT License is in
 * third_party/espui/LICENSE of this adapter, and the notices in its NOTICE.
 *
 * Changed by the ThingFace ESPUI adapter (2026, F2 T16.2): see ESPUI.h. In this file: the web server, its file
 * handlers, the /heap page, the captive portal and the LittleFS functions are gone (the front is the bundle the cloud
 * serves); onWsEvent is onDevUIMessage and onDevUIEvent (the tabs are DevUI's sessions); begin starts DevUI; the
 * clients' map is guarded by ClientsSemaphore; a graph's point goes to one tab when clientId names one (ESPUI 2.2.4
 * compared an unsigned id with 0 and always sent it to all). Each change is marked "ThingFace:". */
#include "ESPUI.h"

#include <functional>

// ThingFace: the UI DevUI embeds: the ESPUI front with the adapter's scripts, packed by the adapter's packer
// (tools/pack_espui.py) from its web/ folder; the files ESPUI served from dataIndexHTML.h... are in it
#include "espui_devui_bundle.h"

ESPUIClientsLock::ESPUIClientsLock()
{
    xSemaphoreTakeRecursive(ESPUI.ClientsSemaphore, portMAX_DELAY);
}

ESPUIClientsLock::~ESPUIClientsLock()
{
    xSemaphoreGiveRecursive(ESPUI.ClientsSemaphore);
}

const DevUIBundle& espuiDevUIBundle()
{
    static const DevUIBundle ui = ESPUI_DEVUI_BUNDLE;
    return ui;
}

// ThingFace: onWsEvent, for the tabs of the device's channel. A tab's client is made by its "bwopen" (the adapter's
// front, when its socket opens: WS_EVT_CONNECT) or by its first message, and goes with its session
// (WS_EVT_DISCONNECT), or with the connection (DEVUI_EV_OFFLINE: every tab's socket closes then).
static void espuiDevUIMessage(const devui_msg_t* m, void*)
{
    ESPUI.onDevUIMessage(m);
}

static void espuiDevUIEvent(const devui_event_t* ev, void*)
{
    ESPUI.onDevUIEvent(ev);
}

static void espuiPendingTimer(TimerHandle_t)
{
    ESPUI.flushPending();
}

ESPUIclient* ESPUIClass::clientOf(uint16_t session, bool create)
{
    auto it = MapOfClients.find(session);
    if (MapOfClients.end() != it)
    {
        return it->second;
    }
    if (!create)
    {
        return nullptr;
    }
    devui_session_info_t info = {};
    if (ESP_OK != DevUI.sessionInfo(session, &info) || !info.open)
    {
        return nullptr; // a message of a tab that closed meanwhile
    }
    ESPUIclient* client = new ESPUIclient(session, info.role);
    MapOfClients[session] = client;
    return client;
}

void ESPUIClass::dropClients()
{
    for (auto& CurrentClient : MapOfClients)
    {
        delete CurrentClient.second;
    }
    MapOfClients.clear();
}

void ESPUIClass::onDevUIMessage(const devui_msg_t* m)
{
    ESPUIClientsLock lock;
    RemoveToBeDeletedControls();

    static const char bwopen[] = "bwopen:";
    if (m->len >= sizeof(bwopen) - 1 && 0 == memcmp(m->data, bwopen, sizeof(bwopen) - 1))
    {
        // a new socket of this tab: as WS_EVT_DISCONNECT and WS_EVT_CONNECT, a fresh client that sends the whole UI
        auto it = MapOfClients.find(m->session);
        if (MapOfClients.end() != it)
        {
            delete it->second;
            MapOfClients.erase(it);
        }
        ESPUIclient* client = clientOf(m->session, true);
        if (nullptr != client)
        {
            client->onConnect();
        }
        return;
    }

    ESPUIclient* client = clientOf(m->session, true);
    if (nullptr != client && client->onData(m->data, m->len))
    {
        // Serial.println("ESPUIClass::OnWsEvent:notify the clients that they need to be updated.");
        NotifyClients(ESPUIclient::UpdateNeeded);
    }
}

void ESPUIClass::onDevUIEvent(const devui_event_t* ev)
{
    {
        ESPUIClientsLock lock;
        switch (ev->type)
        {
            case DEVUI_EV_SESSION_CLOSE:
            {
                auto it = MapOfClients.find(ev->session);
                if (MapOfClients.end() != it)
                {
                    delete it->second;
                    MapOfClients.erase(it);
                }
                break;
            }
            case DEVUI_EV_OFFLINE:
                dropClients();
                break;
            case DEVUI_EV_TX_READY:
                flushPending();
                break;
            default:
                break;
        }
    }
    if (nullptr != appEventCb)
    {
        appEventCb(ev, appEventCtx);
    }
}

void ESPUIClass::onEvent(DevUIClass::EventCallback cb, void* ctx)
{
    ESPUIClientsLock lock;
    appEventCb = cb;
    appEventCtx = ctx;
}

void ESPUIClass::flushPending()
{
    // from the timer's task it never waits for the mutex: the next tick tries again
    if (pdTRUE != xSemaphoreTakeRecursive(ClientsSemaphore, 0))
    {
        armPendingTimer();
        return;
    }
    bool waiting = false;
    for (auto& CurrentClient : MapOfClients)
    {
        waiting |= CurrentClient.second->Flush();
    }
    if (waiting)
    {
        armPendingTimer();
    }
    xSemaphoreGiveRecursive(ClientsSemaphore);
}

void ESPUIClass::armPendingTimer()
{
    // DEVUI_EV_TX_READY says when the queue has room again; the plan's rate (DEVUI_ERR_OVER_QUOTA) has no event, so
    // this timer tries again in 100 ms either way
    if (nullptr != PendingTimer && pdFALSE == xTimerIsTimerActive(PendingTimer))
    {
        xTimerStart(PendingTimer, 0);
    }
}

uint16_t ESPUIClass::addControl(ControlType type, const char* label)
{
    return addControl(type, label, String(""));
}

uint16_t ESPUIClass::addControl(ControlType type, const char* label, const String& value)
{
    return addControl(type, label, value, ControlColor::Turquoise);
}

uint16_t ESPUIClass::addControl(ControlType type, const char* label, const String& value, ControlColor color)
{
    return addControl(type, label, value, color, Control::noParent);
}

uint16_t ESPUIClass::addControl(
    ControlType type, const char* label, const String& value, ControlColor color, uint16_t parentControl)
{
    return addControl(type, label, value, color, parentControl, new Control(type, label, nullptr, value, color, true, parentControl));
}

uint16_t ESPUIClass::addControl(ControlType type, const char* label, const String& value, ControlColor color,
    uint16_t parentControl, std::function<void(Control*, int)> callback)
{
    uint16_t id = addControl(type, label, value, color, parentControl);
    // set the original style callback
    getControl(id)->callback = callback;
    return id;
}

uint16_t ESPUIClass::addControl(
    ControlType type, const char* label, const String& value, ControlColor color, uint16_t parentControl, Control* control)
{
#ifdef ESP32
    xSemaphoreTake(ControlsSemaphore, portMAX_DELAY);
#endif // def ESP32

    if (controls == nullptr)
    {
        controls = control;
    }
    else
    {
        Control* iterator = controls;

        while (iterator->next != nullptr)
        {
            iterator = iterator->next;
        }

        iterator->next = control;
    }

    controlCount++;

#ifdef ESP32
    xSemaphoreGive(ControlsSemaphore);
#endif // def ESP32

    NotifyClients(ClientUpdateType_t::RebuildNeeded);

    return control->id;
}

bool ESPUIClass::removeControl(uint16_t id, bool force_rebuild_ui)
{
    bool Response = false;

    Control* control = getControl(id);
    if (control)
    {
        Response = true;
        control->DeleteControl();
        controlCount--;

        if (force_rebuild_ui)
        {
            jsonReload();
        }
        else
        {
            NotifyClients(ClientUpdateType_t::RebuildNeeded);
        }
    }
#ifdef DEBUG_ESPUI
    else
    {
        // Serial.println(String("Could not Remove Control ") + String(id));
    }
#endif // def DEBUG_ESPUI

    return Response;
}

void ESPUIClass::RemoveToBeDeletedControls()
{
#ifdef ESP32
    xSemaphoreTake(ControlsSemaphore, portMAX_DELAY);
#endif // def ESP32

    Control* PreviousControl = nullptr;
    Control* CurrentControl = controls;

    while (nullptr != CurrentControl)
    {
        Control* NextControl = CurrentControl->next;
        if (CurrentControl->ToBeDeleted())
        {
            if (CurrentControl == controls)
            {
                // this is the root control
                controls = NextControl;
            }
            else
            {
                PreviousControl->next = NextControl;
            }
            delete CurrentControl;
            CurrentControl = NextControl;
        }
        else
        {
            PreviousControl = CurrentControl;
            CurrentControl = NextControl;
        }
    }
#ifdef ESP32
    xSemaphoreGive(ControlsSemaphore);
#endif // def ESP32
}

uint16_t ESPUIClass::label(const char* label, ControlColor color, const String& value)
{
    return addControl(ControlType::Label, label, value, color);
}

uint16_t ESPUIClass::graph(const char* label, ControlColor color)
{
    return addControl(ControlType::Graph, label, "", color);
}

uint16_t ESPUIClass::slider(
    const char* label, std::function<void(Control*, int)> callback, ControlColor color, int value, int min, int max)
{
    uint16_t sliderId
        = addControl(ControlType::Slider, label, String(value), color, Control::noParent, callback);
    addControl(ControlType::Min, label, String(min), ControlColor::None, sliderId);
    addControl(ControlType::Max, label, String(max), ControlColor::None, sliderId);
    return sliderId;
}

uint16_t ESPUIClass::button(const char* label, std::function<void(Control*, int)> callback, ControlColor color, const String& value)
{
    return addControl(ControlType::Button, label, value, color, Control::noParent, callback);
}

uint16_t ESPUIClass::switcher(const char* label, std::function<void(Control*, int)> callback, ControlColor color, bool startState)
{
    return addControl(ControlType::Switcher, label, startState ? "1" : "0", color, Control::noParent, callback);
}

uint16_t ESPUIClass::pad(const char* label, std::function<void(Control*, int)> callback, ControlColor color)
{
    return addControl(ControlType::Pad, label, "", color, Control::noParent, callback);
}

uint16_t ESPUIClass::padWithCenter(const char* label, std::function<void(Control*, int)> callback, ControlColor color)
{
    return addControl(ControlType::PadWithCenter, label, "", color, Control::noParent, callback);
}

uint16_t ESPUIClass::number(
    const char* label, std::function<void(Control*, int)> callback, ControlColor color, int number, int min, int max)
{
    uint16_t numberId = addControl(ControlType::Number, label, String(number), color, Control::noParent, callback);
    addControl(ControlType::Min, label, String(min), ControlColor::None, numberId);
    addControl(ControlType::Max, label, String(max), ControlColor::None, numberId);
    return numberId;
}

uint16_t ESPUIClass::gauge(const char* label, ControlColor color, int number, int min, int max)
{
    uint16_t numberId = addControl(ControlType::Gauge, label, String(number), color, Control::noParent);
    addControl(ControlType::Min, label, String(min), ControlColor::None, numberId);
    addControl(ControlType::Max, label, String(max), ControlColor::None, numberId);
    return numberId;
}

uint16_t ESPUIClass::separator(const char* label)
{
    return addControl(ControlType::Separator, label, "", ControlColor::Alizarin, Control::noParent, nullptr);
}

uint16_t ESPUIClass::fileDisplay(const char* label, ControlColor color, String filename)
{
    return addControl(ControlType::FileDisplay, label, filename, color, Control::noParent);
}

uint16_t ESPUIClass::accelerometer(const char* label, std::function<void(Control*, int)> callback, ControlColor color)
{
    return addControl(ControlType::Accel, label, "", color, Control::noParent, callback);
}

uint16_t ESPUIClass::text(const char* label, std::function<void(Control*, int)> callback, ControlColor color, const String& value)
{
    return addControl(ControlType::Text, label, value, color, Control::noParent, callback);
}

Control* ESPUIClass::getControl(uint16_t id)
{
#ifdef ESP32
    xSemaphoreTake(ControlsSemaphore, portMAX_DELAY);
    Control* Response = getControlNoLock(id);
    xSemaphoreGive(ControlsSemaphore);
    return Response;
#else
    return getControlNoLock(id);
#endif // !def ESP32
}

// WARNING: Anytime you walk the chain of controllers, the protection semaphore
//          MUST be locked. This function assumes that the semaphore is locked
//          at the time it is called. Make sure YOU locked it :)
Control* ESPUIClass::getControlNoLock(uint16_t id)
{
    Control* Response = nullptr;
    Control* control = controls;

    while (nullptr != control)
    {
        if (control->id == id)
        {
            if (!control->ToBeDeleted())
            {
                Response = control;
            }
            break;
        }
        control = control->next;
    }

    return Response;
}

void ESPUIClass::updateControl(Control* control, int)
{
    if (!control)
    {
        return;
    }
    // tell the control it has been updated
    control->SetControlChangedId(ESPUI.GetNextControlChangeId());
    NotifyClients(ClientUpdateType_t::UpdateNeeded);
}

uint32_t ESPUIClass::GetNextControlChangeId()
{
    if(uint32_t(-1) == ControlChangeID)
    {
        // force a reload which resets the counters
        jsonReload();
    }
    return ++ControlChangeID;
}

void ESPUIClass::setPanelStyle(uint16_t id, const String& style, int clientId)
{
    Control* control = getControl(id);
    if (control)
    {
        control->panelStyle = style;
        updateControl(control, clientId);
    }
}

void ESPUIClass::setElementStyle(uint16_t id, const String& style, int clientId)
{
    Control* control = getControl(id);
    if (control)
    {
        control->elementStyle = style;
        updateControl(control, clientId);
    }
}

void ESPUIClass::setInputType(uint16_t id, const String& type, int clientId)
{
    Control* control = getControl(id);
    if (control)
    {
        control->inputType = type;
        updateControl(control, clientId);
    }
}

void ESPUIClass::setPanelWide(uint16_t id, bool wide)
{
    Control* control = getControl(id);
    if (control)
    {
        control->wide = wide;
    }
}

void ESPUIClass::setEnabled(uint16_t id, bool enabled, int clientId)
{
    Control* control = getControl(id);
    if (control)
    {
        // Serial.println(String("CreateAllowed: id: ") + String(clientId) + " State: " + String(enabled));
        control->enabled = enabled;
        updateControl(control, clientId);
    }
}

void ESPUIClass::setVertical(uint16_t id, bool vert)
{
    Control* control = getControl(id);
    if (control)
    {
        control->vertical = vert;
    }
}

void ESPUIClass::updateControl(uint16_t id, int clientId)
{
    Control* control = getControl(id);

    if (!control)
    {
#if defined(DEBUG_ESPUI)
        if (verbosity)
        {
            Serial.printf_P(PSTR("Error: Update Control: There is no control with ID %d\n"), id);
        }
#endif
        return;
    }

    updateControl(control, clientId);
}

void ESPUIClass::updateControlValue(Control* control, const String& value, int clientId)
{
    if (!control)
    {
        return;
    }

    control->value = value;
    updateControl(control, clientId);
}

void ESPUIClass::updateControlValue(uint16_t id, const String& value, int clientId)
{
    Control* control = getControl(id);

    if (!control)
    {
#if defined(DEBUG_ESPUI)
        if (verbosity)
        {
            Serial.printf_P(PSTR("Error: updateControlValue Control: There is no control with ID %d\n"), id);
        }
#endif
        return;
    }

    updateControlValue(control, value, clientId);
}

void ESPUIClass::updateControlLabel(uint16_t id, const char* value, int clientId)
{
    updateControlLabel(getControl(id), value, clientId);
}

void ESPUIClass::updateControlLabel(Control* control, const char* value, int clientId)
{
    if (!control)
    {
#if defined(DEBUG_ESPUI)
        if (verbosity)
        {
            Serial.printf_P(PSTR("Error: updateControlLabel Control: There is no control with the requested ID \n"));
        }
#endif
        return;
    }
    control->label = value;
    updateControl(control, clientId);
}

void ESPUIClass::updateVisibility(uint16_t id, bool visibility, int clientId)
{
    Control* control = getControl(id);
    if (control)
    {
        control->visible = visibility;
        updateControl(control, clientId);
    }
}

void ESPUIClass::print(uint16_t id, const String& value)
{
    updateControlValue(id, value);
}

void ESPUIClass::updateLabel(uint16_t id, const String& value)
{
    updateControlValue(id, value);
}

void ESPUIClass::updateButton(uint16_t id, const String& value)
{
    updateControlValue(id, value);
}

void ESPUIClass::updateSlider(uint16_t id, int nValue, int clientId)
{
    updateControlValue(id, String(nValue), clientId);
}

void ESPUIClass::updateSwitcher(uint16_t id, bool nValue, int clientId)
{
    updateControlValue(id, String(nValue ? "1" : "0"), clientId);
}

void ESPUIClass::updateNumber(uint16_t id, int number, int clientId)
{
    updateControlValue(id, String(number), clientId);
}

void ESPUIClass::updateText(uint16_t id, const String& text, int clientId)
{
    updateControlValue(id, text, clientId);
}

void ESPUIClass::updateSelect(uint16_t id, const String& text, int clientId)
{
    updateControlValue(id, text, clientId);
}

void ESPUIClass::updateGauge(uint16_t id, int number, int clientId)
{
    updateControlValue(id, String(number), clientId);
}

void ESPUIClass::updateTime(uint16_t id, int clientId)
{
    updateControl(id, clientId);
}

void ESPUIClass::clearGraph(uint16_t id, int clientId)
{
    do // once
    {
        Control* control = getControl(id);
        if (!control)
        {
            break;
        }

        AllocateJsonDocument(document, jsonUpdateDocumentSize);
        JsonObject root = document.to<JsonObject>();

        root[F("type")] = (int)ControlType::Graph + UpdateOffset;
        root[F("value")] = 0;
        root[F("id")] = control->id;

        SendJsonDocToWebSocket(document, clientId);

    } while (false);
}

void ESPUIClass::addGraphPoint(uint16_t id, int nValue, int clientId)
{
    do // once
    {
        Control* control = getControl(id);
        if (!control)
        {
            break;
        }

        AllocateJsonDocument(document, jsonUpdateDocumentSize);
        JsonObject root = document.to<JsonObject>();

        root[F("type")] = (int)ControlType::GraphPoint;
        root[F("value")] = nValue;
        root[F("id")] = control->id;

        SendJsonDocToWebSocket(document, clientId);

    } while (false);
}

// ThingFace: clientId < 0 sends to every tab, else to that one (ESPUI 2.2.4 tested "0 > clientId" on an unsigned id,
// so it always sent to all); a graph's message waits for no acknowledgement, so it may be dropped when the tab's
// Pending is full (ESPUIclient::Send)
bool ESPUIClass::SendJsonDocToWebSocket(ArduinoJson::JsonDocument& document, int clientId)
{
    bool Response = false;
    ESPUIClientsLock lock;
    if (MapOfClients.empty() || DEVUI_STATUS_ONLINE != DevUI.status())
    {
        return false;
    }
    String json;
    serializeJson(document, json);

    if (0 <= clientId)
    {
        if (MapOfClients.end() != MapOfClients.find(clientId))
        {
            Response = MapOfClients[clientId]->Send(json, true);
        }
    }
    else
    {
        for (auto CurrentClient : MapOfClients)
        {
            Response |= CurrentClient.second->Send(json, true);
        }
    }

    return Response;
}

void ESPUIClass::jsonDom(uint16_t, void*, bool)
{
    NotifyClients(ClientUpdateType_t::RebuildNeeded);
}

// Tell all of the clients that they need to ask for an upload of the control data.
void ESPUIClass::NotifyClients(ClientUpdateType_t newState)
{
    ESPUIClientsLock lock; // ThingFace
    for (auto& CurrentClient : MapOfClients)
    {
        CurrentClient.second->NotifyClient(newState);
    }
}

void ESPUIClass::jsonReload()
{
    ESPUIClientsLock lock; // ThingFace
    for (auto& CurrentClient : MapOfClients)
    {
        // Serial.println("Requesting Reload");
        CurrentClient.second->NotifyClient(ClientUpdateType_t::ReloadNeeded);
    }
}

// ThingFace: the UI is the bundle in every begin (no file system on the device)
void ESPUIClass::beginSPIFFS(const char* _title, const char* username, const char* password, uint16_t port)
{
    begin(_title, username, password, port);
}

void ESPUIClass::beginLITTLEFS(const char* _title, const char* username, const char* password, uint16_t port)
{
    begin(_title, username, password, port);
}

// ThingFace: starts DevUI with the ESPUI front; the login is the cloud's, and nothing listens on the port
void ESPUIClass::begin(const char* _title, const char* username, const char* password, uint16_t)
{
    if (nullptr != username || nullptr != password)
    {
        Serial.println(F("ESPUI: usuário e senha não se usam com a ThingFace: quem abre a página é quem entrou no "
                         "portal com acesso à placa"));
    }
    devui_config_t config = DEVUI_CONFIG_DEFAULT();
    ui_title = _title;
    startDevUI(config);
}

void ESPUIClass::begin(const char* _title, const devui_config_t& config)
{
    ui_title = _title;
    startDevUI(config);
}

void ESPUIClass::startDevUI(devui_config_t config)
{
    if (started)
    {
        return;
    }
    const DevUIBundle& ui = espuiDevUIBundle();
    config.bundle = ui.bundle;
    config.bundle_size = ui.bundle_size;
    config.manifest = ui.manifest;
    config.manifest_size = ui.manifest_size;
    // a reader's tab asks for the UI and acknowledges its chunks; ESPUIclient::onData takes no change from it
    config.options |= DEVUI_OPT_READER_DATA;
    if (nullptr == PendingTimer)
    {
        PendingTimer = xTimerCreate("espui", pdMS_TO_TICKS(100), pdFALSE, nullptr, espuiPendingTimer);
    }
    DevUI.onMessage(espuiDevUIMessage);
    DevUI.onEvent(espuiDevUIEvent);
    devui_err_t rc = DevUI.begin(config);
    if (ESP_OK != rc)
    {
        Serial.printf("ESPUI: DevUI.begin falhou: %s (0x%x)\n", esp_err_to_name(rc), (unsigned)rc);
        return;
    }
    started = true;

#if defined(DEBUG_ESPUI)
    if (verbosity)
    {
        Serial.println(F("UI Initialized"));
    }
#endif
}

void ESPUIClass::setVerbosity(Verbosity v)
{
    verbosity = v;
}

ESPUIClass ESPUI;
