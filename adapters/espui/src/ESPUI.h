/* SPDX-License-Identifier: MIT
 * Copyright (c) 2017 Lukas Bachschwell (s00500)
 * ESPUI 2.2.4 (https://github.com/s00500/ESPUI, tag 2.2.4, commit 356d5b1), src/ESPUI.h; the MIT License is in
 * third_party/espui/LICENSE of this adapter, and the notices in its NOTICE.
 *
 * Changed by the ThingFace ESPUI adapter (2026, F2 T16.2): the UI goes through the ThingFace cloud, so there is no
 * web server, no WebSocket server and no file system on the device; the clients of ESPUI are the tabs of the device's
 * channel (the sessions of DevUI), and the UI is the bundle the adapter embeds. In this file: the includes (DevUI in
 * place of ESPAsyncWebServer, AsyncTCP and LittleFS; ESP32 only); begin() starts DevUI; beginLITTLEFS and beginSPIFFS
 * are begin(); prepareFileSystem, list, writeFile, WebServer() and WebSocket() are gone; onWsEvent is
 * onDevUIMessage and onDevUIEvent; the clients' map is guarded; jsonInitialDocumentSize is 3000 (the SDK's largest
 * message is 4 KB). Each change is marked "ThingFace:". */
#pragma once

// comment out to turn off debug output
// #define DEBUG_ESPUI true

#include <Arduino.h>

#include <ArduinoJson.h>
#if ARDUINOJSON_VERSION_MAJOR > 6
    #define AllocateJsonDocument(name, size)    JsonDocument name
    #define AllocateJsonArray(doc, name)        doc[name].to<JsonArray>()
    #define AllocateJsonObject(doc)             doc.add<JsonObject>()
    #define AllocateNamedJsonObject(t, s, n)    t[n] = s
#else
    #define AllocateJsonDocument(name, size)    DynamicJsonDocument name(size)
    #define AllocateJsonArray(doc, name)        doc.createNestedArray(name)
    #define AllocateJsonObject(doc)             doc.createNestedObject()
    #define AllocateNamedJsonObject(t, s, n)    t = s.createNestedObject(n)
#endif

#include <stdlib_noniso.h>
#include <map>

// ThingFace: the device's channel of the ThingFace SDK in place of ESPAsyncWebServer, AsyncTCP and LittleFS
#if !defined(ESP32)
#error "The ThingFace ESPUI adapter runs on the ESP32 family (the ThingFace SDK's targets)"
#endif
#include <DevUI.h>
#include "WiFi.h"
#include "freertos/timers.h"

#include "ESPUIcontrol.h"
#include "ESPUIclient.h"

// Message Types (and control types)

enum MessageTypes : uint8_t
{
    InitialGui = 200,
    Reload = 201,
    ExtendGUI = 210,
    UpdateGui = 220,
    ExtendedUpdateGui = 230,
};

#define UI_INITIAL_GUI  MessageTypes::InitialGui
#define UI_EXTEND_GUI   MessageTypes::ExtendGUI
#define UI_RELOAD       MessageTypes::Reload

// Values
#define B_DOWN -1
#define B_UP 1

#define P_LEFT_DOWN -2
#define P_LEFT_UP 2
#define P_RIGHT_DOWN -3
#define P_RIGHT_UP 3
#define P_FOR_DOWN -4
#define P_FOR_UP 4
#define P_BACK_DOWN -5
#define P_BACK_UP 5
#define P_CENTER_DOWN -6
#define P_CENTER_UP 6

#define S_ACTIVE -7
#define S_INACTIVE 7

#define SL_VALUE 8
#define N_VALUE 9
#define T_VALUE 10
#define S_VALUE 11
#define TM_VALUE 12

enum Verbosity : uint8_t
{
    Quiet = 0,
    Verbose,
    VerboseJSON
};

class ESPUIClass
{
public:
    ESPUIClass()
    {
#ifdef ESP32
        ControlsSemaphore = xSemaphoreCreateMutex();
        xSemaphoreGive(ControlsSemaphore);
#endif // def ESP32
        ClientsSemaphore = xSemaphoreCreateRecursiveMutex(); // ThingFace
	}
    unsigned int jsonUpdateDocumentSize = 2000;
    // ThingFace: each message of the device is at most 4 KB (the SDK's send queue, devui.h): ESPUI estimates the
    // chunks of the UI with room to spare (3 times each label and value), so 3000 keeps them below it
    unsigned int jsonInitialDocumentSize = 3000;
    unsigned int jsonChunkNumberMax = 0;
    bool sliderContinuous = false;
	bool captivePortal = true; // ThingFace: kept for the sketches that set it; nothing serves a captive portal

    void setVerbosity(Verbosity verbosity);
    // ThingFace: starts the ThingFace SDK (DevUI.begin) with the ESPUI front as the device's UI, after WiFi.begin;
    // the pairing code goes to the serial. The login is the cloud's: username and password are not used (a warning
    // goes to the serial when they are given), and nothing listens on the port.
    void begin(const char* _title, const char* username = nullptr, const char* password = nullptr,
        uint16_t port = 80);
    // ThingFace: begin with a whole devui_config_t (project_key, fw_version, options...): its bundle and manifest are
    // replaced by the ESPUI front's, and DEVUI_OPT_READER_DATA is added (a reader's tab needs it to ask for the UI;
    // the adapter takes no control's change from a reader)
    void begin(const char* _title, const devui_config_t& config);
    // ThingFace: the UI comes from the bundle in both: the same as begin
    void beginSPIFFS(const char* _title, const char* username = nullptr, const char* password = nullptr,
        uint16_t port = 80);
    void beginLITTLEFS(const char* _title, const char* username = nullptr, const char* password = nullptr,
        uint16_t port = 80);

    // ThingFace: DevUI's callbacks, set by begin (the SDK's task); public for the C trampolines only
    void onDevUIMessage(const devui_msg_t* m);
    void onDevUIEvent(const devui_event_t* ev);
    // ThingFace: the app's events of DevUI (DevUI.onEvent would take the adapter's place): called after the
    // adapter saw each one, in the SDK's task (short, no blocking)
    void onEvent(DevUIClass::EventCallback cb, void* ctx = nullptr);
    // ThingFace: messages queued for a tab while the SDK's queue was full go out from here (DEVUI_EV_TX_READY and a
    // timer); public for the timer's trampoline only
    void flushPending();

    uint16_t addControl(ControlType type, const char* label);
    uint16_t addControl(ControlType type, const char* label, const String& value);
    uint16_t addControl(ControlType type, const char* label, const String& value, ControlColor color);
    uint16_t addControl(ControlType type, const char* label, const String& value, ControlColor color, uint16_t parentControl);
    uint16_t addControl(ControlType type, const char* label, const String& value, ControlColor color, uint16_t parentControl, std::function<void(Control*, int)> callback);

    bool removeControl(uint16_t id, bool force_rebuild_ui = false);

    // create Elements
    // Create Event Button
    uint16_t button(const char* label, std::function<void(Control*, int)> callback, ControlColor color, const String& value = "");
    uint16_t switcher(const char* label, std::function<void(Control*, int)> callback, ControlColor color, bool startState = false); // Create Toggle Button
    uint16_t pad(const char* label, std::function<void(Control*, int)> callback, ControlColor color); // Create Pad Control
    uint16_t padWithCenter(const char* label, std::function<void(Control*, int)> callback, ControlColor color); // Create Pad Control with Centerbutton
    uint16_t slider(const char* label, std::function<void(Control*, int)> callback, ControlColor color, int value, int min = 0, int max = 100); // Create Slider Control
    uint16_t number(const char* label, std::function<void(Control*, int)> callback, ControlColor color, int value, int min = 0, int max = 100); // Create a Number Input Control
    uint16_t text(const char* label, std::function<void(Control*, int)> callback, ControlColor color, const String& value = ""); // Create a Text Input Control

    // Output only
    uint16_t label(const char* label, ControlColor color,
        const String& value = ""); // Create Label
    uint16_t graph(const char* label, ControlColor color); // Create Graph display
    uint16_t gauge(const char* label, ControlColor color, int value, int min = 0,
        int max = 100); // Create Gauge display
    uint16_t separator(const char* label); //Create separator
    uint16_t fileDisplay(const char* label, ControlColor color, String filename);

    // Input only
    uint16_t accelerometer(const char* label, std::function<void(Control*, int)> callback, ControlColor color);

    // Update Elements

    Control* getControl(uint16_t id);
    Control* getControlNoLock(uint16_t id);

    // Update Elements
    void updateControlValue(uint16_t id, const String& value, int clientId = -1);
    void updateControlValue(Control* control, const String& value, int clientId = -1);

    void updateControlLabel(uint16_t control, const char * value, int clientId = -1);
    void updateControlLabel(Control* control, const char * value, int clientId = -1);

    void updateControl(uint16_t id, int clientId = -1);
    void updateControl(Control* control, int clientId = -1);

    void print(uint16_t id, const String& value);
    void updateLabel(uint16_t id, const String& value);
    void updateButton(uint16_t id, const String& value);
    void updateSwitcher(uint16_t id, bool nValue, int clientId = -1);
    void updateSlider(uint16_t id, int nValue, int clientId = -1);
    void updateNumber(uint16_t id, int nValue, int clientId = -1);
    void updateText(uint16_t id, const String& nValue, int clientId = -1);
    void updateSelect(uint16_t id, const String& nValue, int clientId = -1);
    void updateGauge(uint16_t id, int number, int clientId);
    void updateTime(uint16_t id, int clientId = -1);

    void clearGraph(uint16_t id, int clientId = -1);
    void addGraphPoint(uint16_t id, int nValue, int clientId = -1);

    void setPanelStyle(uint16_t id, const String& style, int clientId = -1);
    void setElementStyle(uint16_t id, const String& style, int clientId = -1);
    void setInputType(uint16_t id, const String& type, int clientId = -1);

    void setPanelWide(uint16_t id, bool wide);
    void setVertical(uint16_t id, bool vert = true);
    void setEnabled(uint16_t id, bool enabled = true, int clientId = -1);

    void updateVisibility(uint16_t id, bool visibility, int clientId = -1);

    // Variables
    const char* ui_title = "ESPUI"; // Store UI Title and Header Name
    Control* controls = nullptr;
    void jsonReload();
    void jsonDom(uint16_t startidx, void* client = nullptr, bool Updating = false); // ThingFace: no AsyncWebSocketClient

    Verbosity verbosity = Verbosity::Quiet;
    uint32_t  GetNextControlChangeId();
    // emulate former extended callback API by using an intermediate lambda (no deprecation)
    uint16_t addControl(ControlType type, const char* label, const String& value, ControlColor color, uint16_t parentControl, std::function<void(Control*, int, void*)> callback, void* userData)
    {
        return addControl(type, label, value, color, parentControl, [callback, userData](Control* sender, int type){ callback(sender, type, userData); });
    }
    uint16_t button(const char* label, std::function<void(Control*, int, void*)> callback, ControlColor color, const String& value, void* userData)
    {
        return button(label, [callback, userData](Control* sender, int type){ callback(sender, type, userData); }, color, value);
    }
    uint16_t switcher(const char* label, std::function<void(Control*, int, void*)> callback, ControlColor color, bool startState, void* userData)
    {
        return switcher(label, [callback, userData](Control* sender, int type){ callback(sender, type, userData); }, color, startState);
    }
    uint16_t pad(const char* label, std::function<void(Control*, int, void*)> callback, ControlColor color, void* userData)
    {
        return pad(label, [callback, userData](Control* sender, int type){ callback(sender, type, userData); }, color);
    }
    uint16_t padWithCenter(const char* label, std::function<void(Control*, int, void*)> callback, ControlColor color, void* userData)
    {
        return padWithCenter(label, [callback, userData](Control* sender, int type){ callback(sender, type, userData); }, color);
    }
    uint16_t slider(const char* label, std::function<void(Control*, int, void*)> callback, ControlColor color, int value, int min, int max, void* userData)
    {
        return slider(label, [callback, userData](Control* sender, int type){ callback(sender, type, userData); }, color, value, min, max);
    }
    uint16_t number(const char* label, std::function<void(Control*, int, void*)> callback, ControlColor color, int value, int min, int max, void* userData)
    {
        return number(label, [callback, userData](Control* sender, int type){ callback(sender, type, userData); }, color, value, min, max);
    }
    uint16_t text(const char* label, std::function<void(Control*, int, void*)> callback, ControlColor color, const String& value, void* userData)
    {
        return text(label, [callback, userData](Control* sender, int type){ callback(sender, type, userData); } , color, value);
    }
    uint16_t accelerometer(const char* label, std::function<void(Control*, int, void*)> callback, ControlColor color, void* userData)
    {
        return accelerometer(label, [callback, userData](Control* sender, int type){ callback(sender, type, userData); }, color);
    }

protected:
    friend class ESPUIclient;
    friend class ESPUIcontrol;
    friend class ESPUIClientsLock;

#ifdef ESP32
    SemaphoreHandle_t ControlsSemaphore = NULL;
#endif // def ESP32
    // ThingFace: the clients' map is used by the SDK's task (the tabs' messages and events), by the app's (the
    // updates) and by the timer's (flushPending): this recursive mutex guards it, and is taken before
    // ControlsSemaphore when both are
    SemaphoreHandle_t ClientsSemaphore = NULL;
    TimerHandle_t PendingTimer = NULL;
    DevUIClass::EventCallback appEventCb = nullptr;
    void* appEventCtx = nullptr;
    bool started = false;

    void        RemoveToBeDeletedControls();
    void        startDevUI(devui_config_t config);
    ESPUIclient* clientOf(uint16_t session, bool create);
    void        dropClients();
    void        armPendingTimer();

    uint16_t controlCount = 0;

    uint16_t addControl(ControlType type, const char* label, const String& value, ControlColor color, uint16_t parentControl, Control* control);

#define ClientUpdateType_t ESPUIclient::ClientUpdateType_t
    void NotifyClients(ClientUpdateType_t newState);
    void NotifyClient(uint32_t WsClientId, ClientUpdateType_t newState);

    bool SendJsonDocToWebSocket(ArduinoJson::JsonDocument& document, int clientId); // ThingFace: int, -1 = all

    std::map<uint32_t, ESPUIclient*> MapOfClients;

    uint32_t    ControlChangeID = 0;
};

// ThingFace: holds the clients' mutex for its scope
class ESPUIClientsLock
{
public:
    ESPUIClientsLock();
    ~ESPUIClientsLock();
};

// ThingFace: the UI the adapter embeds (the ESPUI front with the adapter's two scripts), as DevUI.begin takes it
const DevUIBundle& espuiDevUIBundle();

extern ESPUIClass ESPUI;
