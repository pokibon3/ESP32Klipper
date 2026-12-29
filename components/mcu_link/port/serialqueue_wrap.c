// Klipper's serialqueue.c, compiled unmodified, with its message blocks in
// PSRAM, plus one helper that needs its private struct definitions.
//
// serialqueue keeps the last 100 sent and 100 received messages for debug
// dumps (~22 KB of heap): the blocks themselves, once they were sent or
// handled.  So on boards with PSRAM all blocks that serialqueue.c allocates
// come from there (malloc() would take the internal RAM for such small
// blocks).  Without PSRAM the host trims the lists right after
// serialqueue_alloc(); the remaining entries keep cycling exactly as before.
//
// This file may be distributed under the terms of the GNU GPLv3 license.

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

#if defined(ESP_PLATFORM) && CONFIG_SPIRAM
#include "esp_heap_caps.h"
#include "msgblock.h"

// message_alloc() and message_fill() of msgblock.c; free() takes both
static struct queue_message *
psram_message_alloc(void)
{
    struct queue_message *qm = heap_caps_malloc_prefer(
        sizeof(*qm), 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
        MALLOC_CAP_DEFAULT);
    memset(qm, 0, sizeof(*qm));
    return qm;
}

static struct queue_message *
psram_message_fill(uint8_t *data, int len)
{
    struct queue_message *qm = psram_message_alloc();
    memcpy(qm->msg, data, len);
    qm->len = len;
    return qm;
}

#define message_alloc psram_message_alloc
#define message_fill psram_message_fill
#endif

#include "serialqueue.c"

static void
trim_list(struct list_head *root, int keep)
{
    int count = 0;
    struct queue_message *qm, *tmp;
    list_for_each_entry_safe(qm, tmp, root, node) {
        if (++count > keep) {
            list_del(&qm->node);
            message_free(qm);
        }
    }
}

void
serialqueue_trim_debug(struct serialqueue *sq, int keep)
{
    if (keep < 1)
        keep = 1;
    pthread_mutex_lock(&sq->lock);
    trim_list(&sq->old_sent, keep);
    pthread_mutex_unlock(&sq->lock);
    pthread_mutex_lock(&sq->receiver.lock);
    trim_list(&sq->receiver.old_receive, keep);
    pthread_mutex_unlock(&sq->receiver.lock);
}
