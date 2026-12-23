/*
 * mqtt_link.h - MQTT 5 client (coreMQTT 5.0.2) over the CMSIS-Driver WiFi sockets (Driver_WiFi0).
 * Used by the net task only: nothing here is thread-safe.
 */
#ifndef MQTT_LINK_H
#define MQTT_LINK_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
  const char *host;                       /* IPv4 address or DNS name */
  uint16_t port;
  const char *client_id, *user, *password;
  const char *will_topic, *will_payload;  /* last will: QoS 1, retained */
} mqtt_link_config_t;

typedef void (*mqtt_message_cb_t)(const char *topic, size_t topic_len, const char *payload, size_t len, int retained);

/* TCP connect (5 s limit), MQTT CONNECT with user, password, last will and a 15 s keep-alive. 0 = ok. */
int mqtt_link_connect(const mqtt_link_config_t *cfg, mqtt_message_cb_t on_message);

/* Subscribes with QoS 1 and waits (5 s at most) for the SUBACK. 0 = the broker granted every topic. */
int mqtt_link_subscribe(const char *const *topics, size_t count);

/* Returns 0 on success. For QoS 1, *packet_id identifies the message for mqtt_link_is_acked(). */
int mqtt_link_publish(const char *topic, const char *payload, size_t len, int qos, int retain, uint16_t *packet_id);
int mqtt_link_is_acked(uint16_t packet_id);

/* Handles incoming packets and keep-alive; waits up to 20 ms for data. 0 = the connection is alive.
 * A silent connection is detected within about 15 s (ping after 10 s, answer expected within 5 s). */
int mqtt_link_poll(void);

/* graceful = 1 sends DISCONNECT (the broker then drops the last will: publish "offline" first). */
void mqtt_link_close(int graceful);

#endif
