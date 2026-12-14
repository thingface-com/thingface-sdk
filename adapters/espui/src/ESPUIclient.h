/* SPDX-License-Identifier: MIT
 * Copyright (c) 2017 Lukas Bachschwell (s00500)
 * ESPUI 2.2.4 (https://github.com/s00500/ESPUI, tag 2.2.4, commit 356d5b1), src/ESPUIclient.h; the MIT License is in
 * third_party/espui/LICENSE of this adapter, and the notices in its NOTICE.
 *
 * Changed by the ThingFace ESPUI adapter (2026, F2 T16.2): a client is a tab of the device's channel (a DevUI
 * session) instead of an AsyncWebSocketClient; onWsEvent is onConnect and onData; what the SDK's queue cannot take now
 * waits in the client (Pending) and goes out in order; a reader's tab only acknowledges. Each change is marked
 * "ThingFace:". */
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <deque>
#include <DevUI.h> // ThingFace: in place of ESPAsyncWebServer.h
#include "ESPUIclientFsm.h"
#include "ESPUIcontrol.h"

class ESPUIclient
{
public:
    enum ClientUpdateType_t
    { // this is an orderd list. highest number is highest priority
        Synchronized    = 0,
        UpdateNeeded    = 1,
        RebuildNeeded   = 2,
        ReloadNeeded    = 3,
    };

protected:
    // bool HasBeenNotified      = false;  // Set when a notification has been sent and we are waiting for a reply
    // bool DelayedNotification  = false;  // set if a delayed notification is needed

    ClientUpdateType_t ClientUpdateType = ClientUpdateType_t::RebuildNeeded;

    // ThingFace: the tab's DevUI session and its role (1 owner, 2 operator, 3 reader)
    uint16_t session = 0;
    uint8_t role = 0;
    // ThingFace: messages the SDK's queue had no room for (ESP_ERR_NO_MEM, DEVUI_ERR_OVER_QUOTA), in order; the
    // ones ESPUI's protocol waits for are never dropped (at most one at a time, by its acknowledgements); a graph's
    // point or clear, sent with no acknowledgement, is dropped when PendingMax are already waiting
    struct PendingMessage
    {
        String json;
        bool droppable;
    };
    std::deque<PendingMessage> Pending;
    static constexpr size_t PendingMax = 16;
    uint32_t Dropped = 0;

    friend class fsm_EspuiClient_state_Idle;
    friend class fsm_EspuiClient_state_SendingUpdate;
    friend class fsm_EspuiClient_state_Rebuilding;
    friend class fsm_EspuiClient_state_WaitForAck;
    friend class fsm_EspuiClient_state_Reloading;
    friend class fsm_EspuiClient_state;

    fsm_EspuiClient_state_Idle          fsm_EspuiClient_state_Idle_imp;
    fsm_EspuiClient_state_SendingUpdate fsm_EspuiClient_state_SendingUpdate_imp;
    fsm_EspuiClient_state_Rebuilding    fsm_EspuiClient_state_Rebuilding_imp;
    fsm_EspuiClient_state_Reloading     fsm_EspuiClient_state_Reloading_imp;
    fsm_EspuiClient_state* pCurrentFsmState = &fsm_EspuiClient_state_Idle_imp;

    time_t      EspuiClientEndTime = 0;

    // bool        NeedsNotification() { return pCurrentFsmState != &fsm_EspuiClient_state_Idle_imp; }

    bool        CanSend();
    void        FillInHeader(ArduinoJson::JsonDocument& document);
    uint32_t    prepareJSONChunk(uint16_t startindex, JsonDocument& rootDoc, bool InUpdateMode, String value);
    bool        SendControlsToClient(uint16_t startidx, ClientUpdateType_t TransferMode, String FragmentRequest);

    bool        SendClientNotification(ClientUpdateType_t value);

private:
    uint32_t    CurrentSyncID = 0;
    uint32_t    NextSyncID = 0;

public:
                ESPUIclient(uint16_t _session, uint8_t _role); // ThingFace: a DevUI session
                ESPUIclient(const ESPUIclient & source);
    virtual     ~ESPUIclient();
    void        NotifyClient(ClientUpdateType_t value);
    // ThingFace: onWsEvent's WS_EVT_CONNECT and WS_EVT_DATA (the tab's socket opened; a text frame of the tab)
    void        onConnect();
    bool        onData(const uint8_t* data, size_t len);
    bool        IsSyncronized();
    uint32_t    id() { return session; }
    uint8_t     Role() { return role; }
    void        SetState(ClientUpdateType_t value);
    bool        SendJsonDocToWebSocket(ArduinoJson::JsonDocument& document);
    // ThingFace: the send to the tab, through the SDK's queue or Pending; droppable as in Pending
    bool        Send(String json, bool droppable);
    // ThingFace: sends what waits in Pending, in order; true when something still waits
    bool        Flush();
    bool        HasPending() { return !Pending.empty(); }

};
