#pragma once

#include <poll.h>
#include <stdbool.h>

#define HWE_FEED_MAX_CLIENTS 8
#define HWE_FEED_SLOTS 3

struct hwe_feed;
struct hwe_mpv;
struct hwe_egl;

struct hwe_feed *hwe_feed_new(const char *socket_path, struct hwe_egl *egl);
void hwe_feed_free(struct hwe_feed *f);

int hwe_feed_fd(struct hwe_feed *f);
void hwe_feed_accept(struct hwe_feed *f);
int hwe_feed_pollfds(struct hwe_feed *f, struct pollfd *fds);

/* Reads client frame acks and watches for disconnects. Pauses mpv while no
 * client is connected and resumes it when one arrives, so a lock without the
 * feed view costs nothing. */
void hwe_feed_poll_clients(struct hwe_feed *f, struct hwe_mpv *m);

void hwe_feed_start(struct hwe_feed *f);
void hwe_feed_stop(struct hwe_feed *f);
bool hwe_feed_running(struct hwe_feed *f);
bool hwe_feed_has_clients(struct hwe_feed *f);
void hwe_feed_set_target_size(struct hwe_feed *f, int width, int height);

/* Publishes one decoded frame to every connected client. Returns 0 when a
 * frame was rendered and sent. */
int hwe_feed_publish(struct hwe_feed *f, struct hwe_mpv *m);
