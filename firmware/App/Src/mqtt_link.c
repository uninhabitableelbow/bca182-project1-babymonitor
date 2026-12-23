/*
 * mqtt_link.c - coreMQTT 5.0.2 client; its transport uses the CMSIS-Driver WiFi socket API.
 * Docs: https://docs.aws.amazon.com/freertos/latest/userguide/coremqtt.html
 */
#include "mqtt_link.h"

#include <string.h>

#include "Driver_WiFi.h"
#include "FreeRTOS.h"
#include "app_log.h"
#include "core_mqtt.h"
#include "json_msg.h"
#include "task.h"

#define RECORDS   8
#define INBOX     3
#define ACKS      8
#define KEEPALIVE_S 15

extern ARM_DRIVER_WIFI Driver_WiFi0;

struct NetworkContext {
  int32_t socket;
};

static NetworkContext_t net = {.socket = -1};
static MQTTContext_t mqtt;
static uint8_t mqtt_buffer[1024];
static MQTTPubAckInfo_t out_records[RECORDS], in_records[RECORDS];
static const char *command_topic;

static struct { uint16_t len; char data[MSG_TOTAL_MAX]; } inbox[INBOX];
static uint32_t in_head, in_tail;
static struct { uint16_t id; uint8_t reason; } acks[ACKS];
static uint32_t ack_head, ack_tail;
static uint16_t suback_id;
static uint8_t suback_reason;

static int32_t transport_send(NetworkContext_t *ctx, const void *buf, size_t len)
{
  int32_t n = Driver_WiFi0.SocketSend(ctx->socket, buf, (uint32_t)len);
  return n == ARM_SOCKET_EAGAIN ? 0 : n;    /* 0 = try again later */
}

static int32_t transport_recv(NetworkContext_t *ctx, void *buf, size_t len)
{
  int32_t n = Driver_WiFi0.SocketRecv(ctx->socket, buf, (uint32_t)len);
  return n == ARM_SOCKET_EAGAIN || n == ARM_SOCKET_ETIMEDOUT ? 0 : n;
}

static uint32_t now_ms(void) { return (uint32_t)xTaskGetTickCount(); }

static uint8_t first_reason(const MQTTDeserializedInfo_t *info)
{
  const MQTTReasonCodeInfo_t *r = info->pReasonCode;
  return r && r->reasonCode && r->reasonCodeLength ? r->reasonCode[0] : 0;   /* a left-out code means success */
}

/* Runs inside MQTT_ProcessLoop: only copies, never publishes. */
static bool event_callback(MQTTContext_t *ctx, MQTTPacketInfo_t *packet, MQTTDeserializedInfo_t *info,
                           MQTTSuccessFailReasonCode_t *reason, MQTTPropBuilder_t *send_props,
                           MQTTPropBuilder_t *get_props)
{
  (void)ctx; (void)reason; (void)send_props; (void)get_props;
  uint8_t type = packet->type & 0xF0u;
  if (type == MQTT_PACKET_TYPE_PUBLISH) {
    const MQTTPublishInfo_t *p = info->pPublishInfo;
    size_t n = strlen(command_topic);
    if (p->topicNameLength != n || memcmp(p->pTopicName, command_topic, n) != 0 || p->payloadLength == 0 ||
        p->payloadLength > MSG_TOTAL_MAX || in_head - in_tail >= INBOX) {
      app_log("MQTT: message dropped (%u bytes)", (unsigned)p->payloadLength);
      return true;
    }
    inbox[in_head % INBOX].len = (uint16_t)p->payloadLength;
    memcpy(inbox[in_head % INBOX].data, p->pPayload, p->payloadLength);
    in_head++;
  } else if (type == MQTT_PACKET_TYPE_PUBACK) {
    acks[ack_head % ACKS].id = info->packetIdentifier;
    acks[ack_head % ACKS].reason = first_reason(info);
    if (++ack_head - ack_tail > ACKS)
      ack_tail = ack_head - ACKS;
  } else if (type == MQTT_PACKET_TYPE_SUBACK) {
    suback_id = info->packetIdentifier;
    suback_reason = first_reason(info);
  }
  return true;
}

static int fail(const char *what, MQTTStatus_t st)
{
  app_log("MQTT: %s failed (%s)", what, MQTT_Status_strerror(st));
  mqtt_link_close();
  return -1;
}

static int open_socket(const mqtt_link_config_t *cfg)
{
  uint8_t ip[4];
  uint32_t ip_len = sizeof ip;
  if (Driver_WiFi0.SocketGetHostByName(cfg->host, ARM_SOCKET_AF_INET, ip, &ip_len) != 0) {
    app_log("MQTT: cannot resolve the broker address");
    return -1;
  }
  net.socket = Driver_WiFi0.SocketCreate(ARM_SOCKET_AF_INET, ARM_SOCKET_SOCK_STREAM, ARM_SOCKET_IPPROTO_TCP);
  if (net.socket < 0) {
    app_log("MQTT: no free socket (%ld)", (long)net.socket);
    return -1;
  }
  int32_t r = Driver_WiFi0.SocketConnect(net.socket, ip, 4, cfg->port);
  if (r != 0) {
    app_log("MQTT: TCP connect to port %u failed (%ld): broker not running, or blocked by the PC firewall", cfg->port,
            (long)r);
    mqtt_link_close();
    return -1;
  }
  uint32_t rcv_ms = 20, snd_ms = 2000, keepalive = 1;   /* short waits: a dead connection must not block this task */
  Driver_WiFi0.SocketSetOpt(net.socket, ARM_SOCKET_SO_RCVTIMEO, &rcv_ms, sizeof rcv_ms);
  Driver_WiFi0.SocketSetOpt(net.socket, ARM_SOCKET_SO_SNDTIMEO, &snd_ms, sizeof snd_ms);
  Driver_WiFi0.SocketSetOpt(net.socket, ARM_SOCKET_SO_KEEPALIVE, &keepalive, sizeof keepalive);
  return 0;
}

int mqtt_link_connect(const mqtt_link_config_t *cfg)
{
  if (open_socket(cfg) != 0)
    return -1;
  command_topic = cfg->command_topic;
  in_head = in_tail = ack_head = ack_tail = 0;
  suback_id = 0;
  memset(&mqtt, 0, sizeof mqtt);
  memset(out_records, 0, sizeof out_records);
  memset(in_records, 0, sizeof in_records);

  const TransportInterface_t transport = {.pNetworkContext = &net, .send = transport_send, .recv = transport_recv};
  const MQTTFixedBuffer_t fixed = {.pBuffer = mqtt_buffer, .size = sizeof mqtt_buffer};
  MQTTStatus_t st = MQTT_Init(&mqtt, &transport, now_ms, event_callback, &fixed);
  if (st == MQTTSuccess)
    st = MQTT_InitStatefulQoS(&mqtt, out_records, RECORDS, in_records, RECORDS, NULL, 0);
  if (st != MQTTSuccess)
    return fail("init", st);

  MQTTConnectInfo_t info = {0};
  info.cleanSession = true;     /* the offline queue is in flash, not in the broker session */
  info.keepAliveSeconds = KEEPALIVE_S;
  info.pClientIdentifier = cfg->client_id;
  info.clientIdentifierLength = strlen(cfg->client_id);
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
  bool session = false;
  st = MQTT_Connect(&mqtt, &info, &will, 5000, &session, NULL, NULL);
  if (st != MQTTSuccess)
    return fail("CONNECT (check user and password)", st);

  MQTTSubscribeInfo_t sub = {0};
  sub.qos = MQTTQoS1;
  sub.pTopicFilter = command_topic;
  sub.topicFilterLength = strlen(command_topic);
  uint16_t id = MQTT_GetPacketId(&mqtt);
  st = MQTT_Subscribe(&mqtt, &sub, 1, id, NULL);
  if (st != MQTTSuccess)
    return fail("SUBSCRIBE", st);
  uint32_t t0 = now_ms();
  while (suback_id != id) {
    if (now_ms() - t0 > 5000u) {
      app_log("MQTT: no answer to SUBSCRIBE");
      mqtt_link_close();
      return -1;
    }
    if (mqtt_link_poll() != 0) {
      mqtt_link_close();
      return -1;
    }
  }
  if (suback_reason >= 0x80u) {
    app_log("MQTT: the broker refused the command topic (0x%02X)", suback_reason);
    mqtt_link_close();
    return -1;
  }
  app_log("MQTT: connected as %s, commands subscribed", cfg->client_id);
  return 0;
}

uint16_t mqtt_link_publish(const char *topic, const char *payload, size_t len, int qos, int retain)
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
    return 0;
  }
  return qos ? id : 1;
}

int mqtt_link_poll(void)
{
  MQTTStatus_t st = MQTT_ProcessLoop(&mqtt);
  if (st != MQTTSuccess && st != MQTTNeedMoreBytes) {
    app_log("MQTT: connection failed (%s)", MQTT_Status_strerror(st));
    return -1;
  }
  return 0;
}

int mqtt_link_next_ack(uint16_t *id, uint8_t *reason)
{
  if (ack_head == ack_tail)
    return 0;
  *id = acks[ack_tail % ACKS].id;
  *reason = acks[ack_tail % ACKS].reason;
  ack_tail++;
  return 1;
}

size_t mqtt_link_next_message(char *buf, size_t cap)
{
  if (in_head == in_tail)
    return 0;
  size_t n = inbox[in_tail % INBOX].len;
  if (n > cap)
    n = cap;
  memcpy(buf, inbox[in_tail % INBOX].data, n);
  in_tail++;
  return n;
}

void mqtt_link_close(void)
{
  if (net.socket >= 0) {
    Driver_WiFi0.SocketClose(net.socket);
    net.socket = -1;
  }
}
