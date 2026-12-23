/* mqtt_link.h - coreMQTT 5.0.2 client over CMSIS-Driver WiFi sockets (Driver_WiFi0). Used by the net task only. */
#ifndef MQTT_LINK_H
#define MQTT_LINK_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
  const char *host;
  uint16_t port;
  const char *client_id, *user, *password;
  const char *will_topic, *will_payload;   /* retained, QoS 1 */
  const char *command_topic;               /* subscribed with QoS 1 */
} mqtt_link_config_t;

/* TCP connect, MQTT CONNECT, SUBSCRIBE and its answer. Returns 0 on success. The strings must stay valid. */
int mqtt_link_connect(const mqtt_link_config_t *cfg);

/* Returns the packet id (QoS 1) or 1 (QoS 0); 0 on failure. */
uint16_t mqtt_link_publish(const char *topic, const char *payload, size_t len, int qos, int retain);

/* Handles incoming packets and keep-alive pings; waits up to about 20 ms. Returns 0 on success. */
int mqtt_link_poll(void);

/* The oldest PUBACK not yet read: 1 and its packet id and MQTT 5 reason (0 = delivered), or 0. */
int mqtt_link_next_ack(uint16_t *id, uint8_t *reason);

/* The oldest message received on command_topic (copied to buf), or 0. */
size_t mqtt_link_next_message(char *buf, size_t cap);

/* Closes the TCP connection without a DISCONNECT, so that the broker publishes the last will. */
void mqtt_link_close(void);

#endif
