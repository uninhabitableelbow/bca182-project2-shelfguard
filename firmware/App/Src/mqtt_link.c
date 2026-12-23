/*
 * mqtt_link.c - see mqtt_link.h. coreMQTT: https://github.com/FreeRTOS/coreMQTT (MIT).
 *
 * Changes against the Lab 4 version (which could only publish):
 *   - user name, password, last will, maximum packet size in CONNECT;
 *   - MQTT_InitStatefulQoS: without it coreMQTT refuses every QoS 1 packet in both directions;
 *   - subscribe, and a callback for incoming messages and acknowledgements;
 *   - writev: header and payload go out in one TCP segment. Before, each part was its own small
 *     segment, and Nagle + delayed ACK on the PC could hold a message back for up to 200 ms.
 */
#include "mqtt_link.h"

#include <string.h>

#include "Driver_WiFi.h"
#include "FreeRTOS.h"
#include "core_mqtt.h"
#include "task.h"

#include "app_log.h"

extern ARM_DRIVER_WIFI Driver_WiFi0;

#define RX_BUFFER    1024u     /* also the maximum packet size we announce to the broker */
#define QOS1_RECORDS 8
#define ACK_RING     8
#define KEEPALIVE_S  15

struct NetworkContext {
  int32_t socket;
};

static NetworkContext_t net = {.socket = -1};
static MQTTContext_t mqtt;
static uint8_t rx_buffer[RX_BUFFER];
static uint8_t tx_buffer[RX_BUFFER];
static MQTTPubAckInfo_t outgoing[QOS1_RECORDS], incoming[QOS1_RECORDS];
static mqtt_message_cb_t message_cb;
static uint16_t acked[ACK_RING];
static unsigned acked_n;
static uint16_t suback_id;
static int suback_ok;

/* ------------------------------------------------------------------ transport ---- */
static int32_t transport_send(NetworkContext_t *ctx, const void *buf, size_t len)
{
  int32_t n = Driver_WiFi0.SocketSend(ctx->socket, buf, (uint32_t)len);
  return n == ARM_SOCKET_EAGAIN ? 0 : n;   /* 0 = try again; coreMQTT gives up after MQTT_SEND_TIMEOUT_MS */
}

static int32_t transport_writev(NetworkContext_t *ctx, TransportOutVector_t *v, size_t count)
{
  size_t n = 0;
  for (size_t i = 0; i < count && n < sizeof tx_buffer; i++) {
    size_t k = v[i].iov_len < sizeof tx_buffer - n ? v[i].iov_len : sizeof tx_buffer - n;
    memcpy(tx_buffer + n, v[i].iov_base, k);
    n += k;
  }
  return transport_send(ctx, tx_buffer, n);   /* a partial send is continued by coreMQTT */
}

static int32_t transport_recv(NetworkContext_t *ctx, void *buf, size_t len)
{
  int32_t n = Driver_WiFi0.SocketRecv(ctx->socket, buf, (uint32_t)len);
  return n == ARM_SOCKET_EAGAIN || n == ARM_SOCKET_ETIMEDOUT ? 0 : n;   /* 0 = no data within 20 ms */
}

static uint32_t now_ms(void) { return (uint32_t)xTaskGetTickCount(); }

/* -------------------------------------------------------------------- packets ---- */
static bool event_callback(MQTTContext_t *ctx, MQTTPacketInfo_t *packet, MQTTDeserializedInfo_t *info,
                           MQTTSuccessFailReasonCode_t *reason, MQTTPropBuilder_t *send_props,
                           MQTTPropBuilder_t *get_props)
{
  (void)ctx; (void)reason; (void)send_props; (void)get_props;
  if ((packet->type & 0xF0u) == MQTT_PACKET_TYPE_PUBLISH) {
    const MQTTPublishInfo_t *p = info->pPublishInfo;
    if (message_cb)
      message_cb(p->pTopicName, p->topicNameLength, p->pPayload, p->payloadLength, p->retain);
    return true;
  }
  int refused = 0;
  if (packet->type == MQTT_PACKET_TYPE_PUBACK || packet->type == MQTT_PACKET_TYPE_SUBACK) {
    const MQTTReasonCodeInfo_t *rc = info->pReasonCode;
    for (size_t i = 0; rc && rc->reasonCode && i < rc->reasonCodeLength; i++)
      refused |= rc->reasonCode[i] >= 0x80u;
  }
  if (packet->type == MQTT_PACKET_TYPE_PUBACK) {
    if (refused)
      app_log("MQTT: the broker refused message %u (check its access rules)", info->packetIdentifier);
    acked[acked_n++ % ACK_RING] = info->packetIdentifier;
  } else if (packet->type == MQTT_PACKET_TYPE_SUBACK) {
    suback_id = info->packetIdentifier;
    suback_ok = !refused;
  } else if (packet->type == MQTT_PACKET_TYPE_DISCONNECT) {
    app_log("MQTT: the broker closed the session");
  }
  return true;
}

/* --------------------------------------------------------------------- public ---- */
int mqtt_link_connect(const mqtt_link_config_t *cfg, mqtt_message_cb_t on_message)
{
  uint8_t ip[4];
  uint32_t ip_len = sizeof ip;
  message_cb = on_message;
  acked_n = 0;
  suback_id = 0;
  memset(acked, 0, sizeof acked);
  if (Driver_WiFi0.SocketGetHostByName(cfg->host, ARM_SOCKET_AF_INET, ip, &ip_len) != 0) {
    app_log("MQTT: cannot resolve the broker address");
    return -1;
  }
  net.socket = Driver_WiFi0.SocketCreate(ARM_SOCKET_AF_INET, ARM_SOCKET_SOCK_STREAM, ARM_SOCKET_IPPROTO_TCP);
  if (net.socket < 0) {
    app_log("MQTT: no socket (%ld)", (long)net.socket);
    return -1;
  }
  int32_t r = Driver_WiFi0.SocketConnect(net.socket, ip, 4, cfg->port);
  if (r != 0) {
    app_log("MQTT: TCP connect to %u.%u.%u.%u:%u failed (%ld): broker running? firewall rule for port %u?", ip[0],
            ip[1], ip[2], ip[3], cfg->port, (long)r, cfg->port);
    mqtt_link_close(0);
    return -1;
  }
  uint32_t rcv_ms = 20;       /* short: one poll never blocks longer than this */
  uint32_t snd_ms = 2000;     /* without it, a dead connection with a full send buffer blocks forever */
  Driver_WiFi0.SocketSetOpt(net.socket, ARM_SOCKET_SO_RCVTIMEO, &rcv_ms, sizeof rcv_ms);
  Driver_WiFi0.SocketSetOpt(net.socket, ARM_SOCKET_SO_SNDTIMEO, &snd_ms, sizeof snd_ms);

  TransportInterface_t transport = {0};
  transport.pNetworkContext = &net;
  transport.send = transport_send;
  transport.recv = transport_recv;
  transport.writev = transport_writev;
  MQTTFixedBuffer_t fixed = {.pBuffer = rx_buffer, .size = sizeof rx_buffer};
  memset(&mqtt, 0, sizeof mqtt);
  memset(outgoing, 0, sizeof outgoing);
  memset(incoming, 0, sizeof incoming);
  MQTTStatus_t st = MQTT_Init(&mqtt, &transport, now_ms, event_callback, &fixed);
  if (st == MQTTSuccess)
    st = MQTT_InitStatefulQoS(&mqtt, outgoing, QOS1_RECORDS, incoming, QOS1_RECORDS, NULL, 0);

  /* The broker must not send us a packet that does not fit: coreMQTT would drop the connection. */
  uint8_t prop_buf[16];
  MQTTPropBuilder_t props = {0};
  const uint8_t for_connect = MQTT_PACKET_TYPE_CONNECT;
  if (st == MQTTSuccess)
    st = MQTTPropertyBuilder_Init(&props, prop_buf, sizeof prop_buf);
  if (st == MQTTSuccess)
    st = MQTTPropAdd_MaxPacketSize(&props, RX_BUFFER, &for_connect);

  if (st == MQTTSuccess) {
    MQTTConnectInfo_t info = {0};
    info.cleanSession = true;             /* no old commands are replayed after a reconnect */
    info.pClientIdentifier = cfg->client_id;
    info.clientIdentifierLength = strlen(cfg->client_id);
    info.keepAliveSeconds = KEEPALIVE_S;
    info.pUserName = cfg->user;
    info.userNameLength = strlen(cfg->user);
    info.pPassword = cfg->password;
    info.passwordLength = strlen(cfg->password);
    MQTTPublishInfo_t will = {0};
    will.qos = MQTTQoS1;
    will.retain = true;
    will.pTopicName = cfg->will_topic;
    will.topicNameLength = strlen(cfg->will_topic);
    will.pPayload = cfg->will_payload;
    will.payloadLength = strlen(cfg->will_payload);
    bool session_present = false;
    st = MQTT_Connect(&mqtt, &info, &will, 5000, &session_present, &props, NULL);
  }
  if (st != MQTTSuccess) {
    app_log("MQTT: CONNECT failed (%s)%s", MQTT_Status_strerror(st),
            st == MQTTServerRefused ? ": wrong user or password?" : "");
    mqtt_link_close(0);
    return -1;
  }
  app_log("MQTT: connected to %u.%u.%u.%u:%u as %s", ip[0], ip[1], ip[2], ip[3], cfg->port, cfg->client_id);
  return 0;
}

int mqtt_link_subscribe(const char *const *topics, size_t count)
{
  MQTTSubscribeInfo_t list[4];
  if (count == 0 || count > 4)
    return -1;
  memset(list, 0, sizeof list);
  for (size_t i = 0; i < count; i++) {
    list[i].qos = MQTTQoS1;
    list[i].pTopicFilter = topics[i];
    list[i].topicFilterLength = strlen(topics[i]);
  }
  uint16_t id = MQTT_GetPacketId(&mqtt);
  suback_id = 0;
  MQTTStatus_t st = MQTT_Subscribe(&mqtt, list, count, id, NULL);
  if (st != MQTTSuccess) {
    app_log("MQTT: SUBSCRIBE failed (%s)", MQTT_Status_strerror(st));
    return -1;
  }
  uint32_t start = now_ms();
  while (suback_id != id) {
    if (mqtt_link_poll() != 0)
      return -1;
    if (now_ms() - start > 5000) {
      app_log("MQTT: no SUBACK within 5 s");
      return -1;
    }
  }
  if (!suback_ok)
    app_log("MQTT: the broker refused a subscription (check its access rules)");
  return suback_ok ? 0 : -1;
}

int mqtt_link_publish(const char *topic, const char *payload, size_t len, int qos, int retain, uint16_t *packet_id)
{
  MQTTPublishInfo_t pub = {0};
  pub.qos = qos ? MQTTQoS1 : MQTTQoS0;
  pub.retain = retain != 0;
  pub.pTopicName = topic;
  pub.topicNameLength = strlen(topic);
  pub.pPayload = payload;
  pub.payloadLength = len;
  uint16_t id = qos ? MQTT_GetPacketId(&mqtt) : 0;
  MQTTStatus_t st = MQTT_Publish(&mqtt, &pub, id, NULL);
  if (st != MQTTSuccess) {
    app_log("MQTT: publish failed (%s)", MQTT_Status_strerror(st));
    return -1;
  }
  if (packet_id)
    *packet_id = id;
  return 0;
}

int mqtt_link_is_acked(uint16_t packet_id)
{
  for (int i = 0; i < ACK_RING; i++)
    if (packet_id && acked[i] == packet_id)
      return 1;
  return 0;
}

int mqtt_link_poll(void)
{
  MQTTStatus_t st = MQTT_ProcessLoop(&mqtt);
  if (st == MQTTSuccess || st == MQTTNeedMoreBytes)
    return mqtt.connectStatus == MQTTConnected ? 0 : -1;
  app_log("MQTT: connection lost (%s)", MQTT_Status_strerror(st));
  return -1;
}

void mqtt_link_close(int graceful)
{
  if (net.socket < 0)
    return;
  if (graceful && mqtt.connectStatus == MQTTConnected)
    MQTT_Disconnect(&mqtt, NULL, NULL);
  mqtt.connectStatus = MQTTNotConnected;
  Driver_WiFi0.SocketClose(net.socket);
  net.socket = -1;
}
