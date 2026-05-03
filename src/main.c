/*
 * BLE keyboard to USB HID bridge skeleton for Seeed XIAO BLE nRF52840.
 *
 * This file is intentionally a bring-up scaffold:
 * - BLE side discovers keyboards advertising HID Service UUID 0x1812.
 * - The next step is to add HOGP report discovery/subscription.
 * - USB HID output should be wired after confirming the Zephyr USB stack
 *   version used by the local SDK.
 */

#include <sample_usbd.h>

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>
#include <zephyr/usb/class/hid.h>
#include <zephyr/usb/class/usbd_hid.h>
#include <zephyr/usb/usbd.h>
#include <string.h>

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/settings/settings.h>

LOG_MODULE_REGISTER(kbd_bridge, LOG_LEVEL_INF);

#define MAX_HID_SUBSCRIPTIONS 4
#define KEYBOARD_REPORT_LEN 8

static const uint8_t usb_hid_report_desc[] = HID_KEYBOARD_REPORT_DESC();
static struct bt_conn *keyboard_conn;
static struct usbd_context *usb_ctx;
static const struct device *usb_hid_dev;
static bool usb_hid_ready;
static uint32_t usb_hid_idle_duration;
static struct bt_gatt_discover_params discover_params;
static struct bt_gatt_discover_params ccc_discover_params[MAX_HID_SUBSCRIPTIONS];
static struct bt_gatt_subscribe_params subscribe_params[MAX_HID_SUBSCRIPTIONS];
static struct bt_uuid_16 discover_uuid = BT_UUID_INIT_16(0);
static uint16_t hid_start_handle;
static uint16_t hid_end_handle;
static uint8_t hid_subscription_count;
static bool hid_discovery_started;

K_MSGQ_DEFINE(usb_report_msgq, KEYBOARD_REPORT_LEN, 8, 1);

static void usb_hid_iface_ready(const struct device *dev, bool ready)
{
	LOG_INF("USB HID interface %s is %s", dev->name,
		ready ? "ready" : "not ready");
	usb_hid_ready = ready;
}

static int usb_hid_get_report(const struct device *dev, uint8_t type,
			      uint8_t id, uint16_t len, uint8_t *buf)
{
	LOG_WRN("USB HID get report not implemented: type %u id %u len %u",
		type, id, len);
	return 0;
}

static int usb_hid_set_report(const struct device *dev, uint8_t type,
			      uint8_t id, uint16_t len, const uint8_t *buf)
{
	if (type == HID_REPORT_TYPE_OUTPUT && len > 0) {
		LOG_HEXDUMP_INF(buf, len, "USB keyboard LED output report");
		return 0;
	}

	LOG_WRN("Unsupported USB HID set report: type %u id %u len %u",
		type, id, len);
	return -ENOTSUP;
}

static void usb_hid_set_idle(const struct device *dev, uint8_t id,
			     uint32_t duration)
{
	usb_hid_idle_duration = duration;
	LOG_INF("USB HID set idle id %u duration %u", id, duration);
}

static uint32_t usb_hid_get_idle(const struct device *dev, uint8_t id)
{
	LOG_INF("USB HID get idle id %u duration %u", id, usb_hid_idle_duration);
	return usb_hid_idle_duration;
}

static void usb_hid_set_protocol(const struct device *dev, uint8_t proto)
{
	LOG_INF("USB HID protocol changed to %s",
		proto == 0U ? "Boot Protocol" : "Report Protocol");
}

static void usb_hid_output_report(const struct device *dev, uint16_t len,
				  const uint8_t *buf)
{
	(void)usb_hid_set_report(dev, HID_REPORT_TYPE_OUTPUT, 0U, len, buf);
}

static struct hid_device_ops usb_hid_ops = {
	.iface_ready = usb_hid_iface_ready,
	.get_report = usb_hid_get_report,
	.set_report = usb_hid_set_report,
	.set_idle = usb_hid_set_idle,
	.get_idle = usb_hid_get_idle,
	.set_protocol = usb_hid_set_protocol,
	.output_report = usb_hid_output_report,
};

static void usb_msg_cb(struct usbd_context *const ctx,
		       const struct usbd_msg *const msg)
{
	LOG_INF("USBD message: %s", usbd_msg_type_string(msg->type));

	if (msg->type == USBD_MSG_CONFIGURATION) {
		LOG_INF("USBD configuration value %d", msg->status);
	}

	if (usbd_can_detect_vbus(ctx)) {
		if (msg->type == USBD_MSG_VBUS_READY) {
			int err = usbd_enable(ctx);

			if (err) {
				LOG_ERR("Failed to enable USB device: %d", err);
			}
		} else if (msg->type == USBD_MSG_VBUS_REMOVED) {
			int err = usbd_disable(ctx);

			if (err) {
				LOG_ERR("Failed to disable USB device: %d", err);
			}
		}
	}
}

static int usb_hid_init(void)
{
	int err;

	usb_hid_dev = DEVICE_DT_GET_ONE(zephyr_hid_device);
	if (!device_is_ready(usb_hid_dev)) {
		LOG_ERR("USB HID device is not ready");
		return -ENODEV;
	}

	err = hid_device_register(usb_hid_dev, usb_hid_report_desc,
				  sizeof(usb_hid_report_desc), &usb_hid_ops);
	if (err) {
		LOG_ERR("Failed to register USB HID keyboard: %d", err);
		return err;
	}

	usb_ctx = sample_usbd_init_device(usb_msg_cb);
	if (!usb_ctx) {
		LOG_ERR("Failed to initialize USB device");
		return -ENODEV;
	}

	err = usbd_enable(usb_ctx);
	if (err && err != -EALREADY) {
		LOG_ERR("Failed to enable USB device: %d", err);
		return err;
	}

	LOG_INF("USB HID keyboard bridge initialized");
	return 0;
}

static void usb_hid_queue_report(const uint8_t *data, uint16_t length)
{
	uint8_t report[KEYBOARD_REPORT_LEN] = { 0 };

	if (length != KEYBOARD_REPORT_LEN) {
		LOG_WRN("Ignoring non-boot HID report length %u", length);
		return;
	}

	memcpy(report, data, sizeof(report));

	if (k_msgq_put(&usb_report_msgq, report, K_NO_WAIT)) {
		LOG_WRN("USB HID report queue full; dropped report");
	}
}

static uint8_t hid_notify(struct bt_conn *conn,
			  struct bt_gatt_subscribe_params *params,
			  const void *data, uint16_t length)
{
	if (!data) {
		LOG_WRN("HID report subscription removed");
		params->value_handle = 0U;
		return BT_GATT_ITER_STOP;
	}

	LOG_INF("HID report notification: handle 0x%04x length %u",
		params->value_handle, length);
	LOG_HEXDUMP_INF(data, length, "HID report");
	usb_hid_queue_report(data, length);

	return BT_GATT_ITER_CONTINUE;
}

static void subscribe_hid_input(struct bt_conn *conn, uint16_t value_handle,
				uint16_t end_handle, const char *name)
{
	if (hid_subscription_count >= ARRAY_SIZE(subscribe_params)) {
		LOG_WRN("Skipping %s: subscription table full", name);
		return;
	}

	struct bt_gatt_subscribe_params *sub =
		&subscribe_params[hid_subscription_count];
	struct bt_gatt_discover_params *ccc =
		&ccc_discover_params[hid_subscription_count];

	memset(sub, 0, sizeof(*sub));
	memset(ccc, 0, sizeof(*ccc));

	sub->notify = hid_notify;
	sub->value = BT_GATT_CCC_NOTIFY;
	sub->value_handle = value_handle;
	sub->ccc_handle = BT_GATT_AUTO_DISCOVER_CCC_HANDLE;
	sub->end_handle = end_handle;
	sub->disc_params = ccc;

	int err = bt_gatt_subscribe(conn, sub);
	if (err && err != -EALREADY) {
		LOG_ERR("Failed to subscribe %s at 0x%04x: %d",
			name, value_handle, err);
		return;
	}

	hid_subscription_count++;
	LOG_INF("Subscribed %s at value handle 0x%04x", name, value_handle);
}

static uint8_t discover_hid(struct bt_conn *conn,
			    const struct bt_gatt_attr *attr,
			    struct bt_gatt_discover_params *params)
{
	if (!attr) {
		if (params->type == BT_GATT_DISCOVER_CHARACTERISTIC) {
			LOG_INF("HID characteristic discovery complete, subscriptions %u",
				hid_subscription_count);
		} else {
			LOG_WRN("HID service not found");
		}

		memset(params, 0, sizeof(*params));
		return BT_GATT_ITER_STOP;
	}

	if (params->type == BT_GATT_DISCOVER_PRIMARY) {
		struct bt_gatt_service_val *service = attr->user_data;

		hid_start_handle = attr->handle + 1;
		hid_end_handle = service->end_handle;
		LOG_INF("HID service found: attr 0x%04x range 0x%04x-0x%04x",
			attr->handle, hid_start_handle, hid_end_handle);

		params->uuid = NULL;
		params->func = discover_hid;
		params->start_handle = hid_start_handle;
		params->end_handle = hid_end_handle;
		params->type = BT_GATT_DISCOVER_CHARACTERISTIC;

		int err = bt_gatt_discover(conn, params);
		if (err) {
			LOG_ERR("Failed to discover HID characteristics: %d", err);
		}

		return BT_GATT_ITER_STOP;
	}

	if (params->type == BT_GATT_DISCOVER_CHARACTERISTIC) {
		struct bt_gatt_chrc *chrc = attr->user_data;
		uint16_t uuid16 = 0;

		if (chrc->uuid->type == BT_UUID_TYPE_16) {
			uuid16 = BT_UUID_16(chrc->uuid)->val;
		}

		LOG_INF("HID characteristic uuid 0x%04x attr 0x%04x value 0x%04x props 0x%02x",
			uuid16, attr->handle, chrc->value_handle, chrc->properties);

		if (uuid16 == BT_UUID_HIDS_BOOT_KB_IN_REPORT_VAL) {
			subscribe_hid_input(conn, chrc->value_handle, hid_end_handle,
					    "boot keyboard input");
		} else if (uuid16 == BT_UUID_HIDS_REPORT_VAL &&
			   (chrc->properties & BT_GATT_CHRC_NOTIFY)) {
			subscribe_hid_input(conn, chrc->value_handle, hid_end_handle,
					    "input report");
		}

		return BT_GATT_ITER_CONTINUE;
	}

	return BT_GATT_ITER_STOP;
}

static void start_hid_discovery(struct bt_conn *conn)
{
	if (hid_discovery_started) {
		return;
	}

	hid_discovery_started = true;
	hid_subscription_count = 0;
	hid_start_handle = 0;
	hid_end_handle = 0;
	memset(&discover_params, 0, sizeof(discover_params));
	memset(subscribe_params, 0, sizeof(subscribe_params));
	memset(ccc_discover_params, 0, sizeof(ccc_discover_params));

	memcpy(&discover_uuid, BT_UUID_HIDS, sizeof(discover_uuid));
	discover_params.uuid = &discover_uuid.uuid;
	discover_params.func = discover_hid;
	discover_params.start_handle = BT_ATT_FIRST_ATTRIBUTE_HANDLE;
	discover_params.end_handle = BT_ATT_LAST_ATTRIBUTE_HANDLE;
	discover_params.type = BT_GATT_DISCOVER_PRIMARY;

	LOG_INF("Discovering HID service");

	int err = bt_gatt_discover(conn, &discover_params);
	if (err) {
		LOG_ERR("Failed to start HID discovery: %d", err);
		hid_discovery_started = false;
	}
}

static void auth_passkey_display(struct bt_conn *conn, unsigned int passkey)
{
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	LOG_INF("Passkey for %s: %06u", addr, passkey);
	LOG_INF("Type this 6-digit passkey on the BLE keyboard, then press Enter");
}

static void auth_cancel(struct bt_conn *conn)
{
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	LOG_WRN("Pairing cancelled: %s", addr);
}

#if defined(CONFIG_BT_SMP_APP_PAIRING_ACCEPT)
static enum bt_security_err auth_pairing_accept(
	struct bt_conn *conn, const struct bt_conn_pairing_feat *const feat)
{
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	LOG_INF("Pairing request from %s: io_cap 0x%02x auth_req 0x%02x "
		"key_size %u init_key 0x%02x resp_key 0x%02x",
		addr, feat->io_capability, feat->auth_req, feat->max_enc_key_size,
		feat->init_key_dist, feat->resp_key_dist);

	return BT_SECURITY_ERR_SUCCESS;
}
#endif

static struct bt_conn_auth_cb auth_callbacks = {
#if defined(CONFIG_BT_SMP_APP_PAIRING_ACCEPT)
	.pairing_accept = auth_pairing_accept,
#endif
	.passkey_display = auth_passkey_display,
	.cancel = auth_cancel,
};

static void pairing_complete(struct bt_conn *conn, bool bonded)
{
	LOG_INF("Pairing complete, bonded: %s", bonded ? "yes" : "no");
}

static void pairing_failed(struct bt_conn *conn, enum bt_security_err reason)
{
	LOG_ERR("Pairing failed: %d", reason);
}

static struct bt_conn_auth_info_cb auth_info_callbacks = {
	.pairing_complete = pairing_complete,
	.pairing_failed = pairing_failed,
};

static bool adv_has_hid_service(struct net_buf_simple *ad)
{
	while (ad->len > 1) {
		uint8_t len = net_buf_simple_pull_u8(ad);

		if (len == 0 || len > ad->len) {
			break;
		}

		uint8_t type = net_buf_simple_pull_u8(ad);
		uint8_t data_len = len - 1;

		if ((type == BT_DATA_UUID16_SOME || type == BT_DATA_UUID16_ALL) &&
		    data_len >= 2) {
			while (data_len >= 2) {
				uint16_t uuid = net_buf_simple_pull_le16(ad);
				data_len -= 2;

				if (uuid == BT_UUID_HIDS_VAL) {
					return true;
				}
			}
		} else {
			net_buf_simple_pull(ad, data_len);
		}
	}

	return false;
}

static void device_found(const bt_addr_le_t *addr, int8_t rssi, uint8_t type,
			 struct net_buf_simple *ad)
{
	char addr_str[BT_ADDR_LE_STR_LEN];

	if (keyboard_conn) {
		return;
	}

	if (type != BT_GAP_ADV_TYPE_ADV_IND &&
	    type != BT_GAP_ADV_TYPE_ADV_DIRECT_IND) {
		return;
	}

	if (!adv_has_hid_service(ad)) {
		return;
	}

	bt_addr_le_to_str(addr, addr_str, sizeof(addr_str));
	LOG_INF("HID keyboard candidate: %s RSSI %d", addr_str, rssi);

	int err = bt_le_scan_stop();
	if (err) {
		LOG_WRN("Failed to stop scan: %d", err);
	}

	err = bt_conn_le_create(addr, BT_CONN_LE_CREATE_CONN,
				BT_LE_CONN_PARAM_DEFAULT, &keyboard_conn);
	if (err) {
		LOG_ERR("Failed to connect: %d", err);
		keyboard_conn = NULL;
		err = bt_le_scan_start(BT_LE_SCAN_ACTIVE, device_found);
		if (err) {
			LOG_ERR("Failed to restart scan: %d", err);
		}
	}
}

static void connected(struct bt_conn *conn, uint8_t conn_err)
{
	char addr[BT_ADDR_LE_STR_LEN];
	int err;

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));

	if (conn_err) {
		LOG_ERR("Failed to connect to %s: 0x%02x", addr, conn_err);
		if (keyboard_conn) {
			bt_conn_unref(keyboard_conn);
			keyboard_conn = NULL;
		}
		(void)bt_le_scan_start(BT_LE_SCAN_ACTIVE, device_found);
		return;
	}

	LOG_INF("Connected: %s", addr);
	err = bt_conn_set_security(conn, BT_SECURITY_L2);
	if (err) {
		LOG_ERR("Failed to request pairing/security: %d", err);
		return;
	}

	LOG_INF("Pairing/security requested");
	LOG_INF("Next after pairing: discover HID service, report map, input reports, then subscribe");
}

static void security_changed(struct bt_conn *conn, bt_security_t level,
			     enum bt_security_err err)
{
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));

	if (err) {
		LOG_ERR("Security failed for %s: level %u err %d", addr, level, err);
		return;
	}

	LOG_INF("Security changed for %s: level %u", addr, level);
	start_hid_discovery(conn);
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	LOG_INF("Disconnected: %s reason 0x%02x", addr, reason);

	if (keyboard_conn) {
		bt_conn_unref(keyboard_conn);
		keyboard_conn = NULL;
	}

	hid_discovery_started = false;
	hid_subscription_count = 0;

	int err = bt_le_scan_start(BT_LE_SCAN_ACTIVE, device_found);
	if (err) {
		LOG_ERR("Failed to restart scan: %d", err);
	}
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
	.connected = connected,
	.disconnected = disconnected,
	.security_changed = security_changed,
};

int main(void)
{
	LOG_INF("XIAO BLE keyboard HID bridge starting, USB bridge test v6");

	int err = usb_hid_init();
	if (err) {
		LOG_ERR("USB HID init failed: %d", err);
		return 0;
	}

	err = bt_enable(NULL);
	if (err) {
		LOG_ERR("Bluetooth init failed: %d", err);
		return 0;
	}

	LOG_INF("Bluetooth initialized");

	if (IS_ENABLED(CONFIG_SETTINGS)) {
		err = settings_load();
		if (err) {
			LOG_WRN("Settings load failed: %d", err);
		} else {
			LOG_INF("Loaded stored BLE settings/bonds");
		}
	}

	err = bt_conn_auth_cb_register(&auth_callbacks);
	if (err) {
		LOG_ERR("Failed to register auth callbacks: %d", err);
		return 0;
	}

	err = bt_conn_auth_info_cb_register(&auth_info_callbacks);
	if (err) {
		LOG_ERR("Failed to register auth info callbacks: %d", err);
		return 0;
	}

	err = bt_le_scan_start(BT_LE_SCAN_ACTIVE, device_found);
	if (err) {
		LOG_ERR("Scanning failed to start: %d", err);
		return 0;
	}

	LOG_INF("Scanning for BLE HID keyboards");

	while (true) {
		uint8_t report[KEYBOARD_REPORT_LEN];

		k_msgq_get(&usb_report_msgq, report, K_FOREVER);

		if (!usb_hid_ready) {
			LOG_WRN("USB HID interface is not ready; dropped BLE report");
			continue;
		}

		if (IS_ENABLED(CONFIG_SAMPLE_USBD_REMOTE_WAKEUP) &&
		    usbd_is_suspended(usb_ctx) && report[2] != 0) {
			err = usbd_wakeup_request(usb_ctx);
			if (err) {
				LOG_ERR("USB remote wakeup failed: %d", err);
				continue;
			}
		}

		err = hid_device_submit_report(usb_hid_dev, sizeof(report), report);
		if (err) {
			LOG_ERR("USB HID submit report failed: %d", err);
		} else {
			LOG_HEXDUMP_INF(report, sizeof(report), "USB HID sent");
		}
	}

	return 0;
}
