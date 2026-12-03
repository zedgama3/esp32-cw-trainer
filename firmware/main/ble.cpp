// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Jared Fowkes (K0JIN)
#include "ble.h"

#include <atomic>
#include <cstring>

#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

namespace {

// NUS UUIDs, little-endian byte order.
const ble_uuid128_t kSvcUuid = BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3,
                                                0xb5, 0x01, 0x00, 0x40, 0x6e);
const ble_uuid128_t kRxUuid = BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3,
                                               0xb5, 0x02, 0x00, 0x40, 0x6e);
const ble_uuid128_t kTxUuid = BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3,
                                               0xb5, 0x03, 0x00, 0x40, 0x6e);

uint16_t g_txHandle;
std::atomic<uint16_t> g_conn{BLE_HS_CONN_HANDLE_NONE};
std::atomic<bool> g_subscribed{false};
std::atomic<uint16_t> g_mtu{23};
StreamBufferHandle_t g_rx;
uint8_t g_ownAddrType;

int access(uint16_t, uint16_t, ble_gatt_access_ctxt* ctxt, void*) {
  if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return 0;
  uint8_t buf[256];
  uint16_t len = 0;
  if (ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof(buf), &len) != 0) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
  xStreamBufferSend(g_rx, buf, len, 0);  // a full buffer drops input rather than stall the stack
  return 0;
}

// Filled in by bleInit (C designated initializers that skip fields trip -Werror in C++).
ble_gatt_chr_def kChrs[3];
ble_gatt_svc_def kSvcs[2];

void advertise();

int gapEvent(ble_gap_event* ev, void*) {
  switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
      if (ev->connect.status == 0) {
        g_conn = ev->connect.conn_handle;
        g_mtu = 23;
        ble_gattc_exchange_mtu(ev->connect.conn_handle, nullptr, nullptr);
      } else {
        advertise();
      }
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      g_conn = BLE_HS_CONN_HANDLE_NONE;
      g_subscribed = false;
      xStreamBufferReset(g_rx);
      advertise();
      break;
    case BLE_GAP_EVENT_SUBSCRIBE:
      if (ev->subscribe.attr_handle == g_txHandle) g_subscribed = ev->subscribe.cur_notify;
      break;
    case BLE_GAP_EVENT_MTU:
      g_mtu = ev->mtu.value;
      break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
      advertise();
      break;
    default:
      break;
  }
  return 0;
}

void advertise() {
  // The 128-bit UUID and the name don't both fit in 31 bytes: UUID in the
  // advert (Web Bluetooth filters on it), name in the scan response.
  ble_hs_adv_fields f = {};
  f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
  f.uuids128 = &kSvcUuid;
  f.num_uuids128 = 1;
  f.uuids128_is_complete = 1;
  if (ble_gap_adv_set_fields(&f) != 0) return;

  ble_hs_adv_fields r = {};
  const char* name = ble_svc_gap_device_name();
  r.name = (const uint8_t*)name;
  r.name_len = (uint8_t)strlen(name);
  r.name_is_complete = 1;
  ble_gap_adv_rsp_set_fields(&r);

  ble_gap_adv_params p = {};
  p.conn_mode = BLE_GAP_CONN_MODE_UND;
  p.disc_mode = BLE_GAP_DISC_MODE_GEN;
  ble_gap_adv_start(g_ownAddrType, nullptr, BLE_HS_FOREVER, &p, gapEvent, nullptr);
}

void onSync() {
  ble_hs_util_ensure_addr(0);
  ble_hs_id_infer_auto(0, &g_ownAddrType);
  advertise();
}

void hostTask(void*) {
  nimble_port_run();
  nimble_port_freertos_deinit();
}

}  // namespace

void bleInit(const char* name) {
  g_rx = xStreamBufferCreate(512, 1);
  if (nimble_port_init() != ESP_OK) return;
  ble_hs_cfg.sync_cb = onSync;
  kChrs[0].uuid = &kRxUuid.u;
  kChrs[0].access_cb = access;
  kChrs[0].flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP;
  kChrs[1].uuid = &kTxUuid.u;
  kChrs[1].access_cb = access;
  kChrs[1].flags = BLE_GATT_CHR_F_NOTIFY;
  kChrs[1].val_handle = &g_txHandle;
  kSvcs[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
  kSvcs[0].uuid = &kSvcUuid.u;
  kSvcs[0].characteristics = kChrs;
  ble_svc_gap_init();
  ble_svc_gatt_init();
  ble_gatts_count_cfg(kSvcs);
  ble_gatts_add_svcs(kSvcs);
  ble_svc_gap_device_name_set(name);
  nimble_port_freertos_init(hostTask);
}

bool bleReady() { return g_conn != BLE_HS_CONN_HANDLE_NONE && g_subscribed; }

void bleSend(const char* data, size_t len) {
  while (len && bleReady()) {
    size_t chunk = g_mtu > 3 ? g_mtu - 3 : 20;
    if (chunk > len) chunk = len;
    // Out of buffers (the phone hasn't caught up): wait a little, give up after ~0.5 s.
    int rc = BLE_HS_ENOMEM;
    for (int tries = 0; tries < 250 && bleReady(); tries++) {
      os_mbuf* om = ble_hs_mbuf_from_flat(data, chunk);
      if (om) {
        rc = ble_gatts_notify_custom(g_conn, g_txHandle, om);  // takes the mbuf either way
        if (rc != BLE_HS_ENOMEM && rc != BLE_HS_EBUSY) break;
      }
      vTaskDelay(pdMS_TO_TICKS(2));
    }
    if (rc != 0) return;  // disconnected or stuck: drop the rest
    data += chunk;
    len -= chunk;
  }
}

size_t bleRead(uint8_t* buf, size_t max) { return g_rx ? xStreamBufferReceive(g_rx, buf, max, 0) : 0; }
