// The FreeRTOS task, notification, semaphore, queue and stream buffer calls
// main/ uses, over pthreads.

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "esp_timer.h"

struct m17_task {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    uint32_t notify;
    TaskFunction_t fn;
    void *arg;
    char name[16];
};

struct m17_sem {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    unsigned count;
};

static __thread struct m17_task *t_self;

static struct m17_task *task_new(void)
{
    struct m17_task *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    pthread_mutex_init(&t->mu, NULL);
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&t->cv, &ca);
    pthread_condattr_destroy(&ca);
    return t;
}

// Absolute CLOCK_MONOTONIC deadline `ticks` ms from now.
static struct timespec deadline(TickType_t ticks)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_sec += ticks / 1000;
    ts.tv_nsec += (long)(ticks % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000;
    }
    return ts;
}

static void *trampoline(void *p)
{
    struct m17_task *t = p;
    t_self = t;
    pthread_setname_np(pthread_self(), t->name);
    t->fn(t->arg);
    return NULL;
}

BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t prio,
                       TaskHandle_t *out)
{
    (void)prio;
    struct m17_task *t = task_new();
    if (!t) return pdFAIL;
    t->fn = fn;
    t->arg = arg;
    strncpy(t->name, name ? name : "task", sizeof(t->name) - 1);

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    // FreeRTOS sizes are bytes on ESP-IDF; leave generous headroom.
    size_t size = stack < 65536 ? 262144 : (size_t)stack * 4;
    pthread_attr_setstacksize(&attr, size);
    if (out) *out = t;
    pthread_t th;
    int rc = pthread_create(&th, &attr, trampoline, t);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        if (out) *out = NULL;
        free(t);
        return pdFAIL;
    }
    return pdPASS;
}

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg,
                                   UBaseType_t prio, TaskHandle_t *out, BaseType_t core)
{
    (void)core;
    return xTaskCreate(fn, name, stack, arg, prio, out);
}

void vTaskDelete(TaskHandle_t task)
{
    // A task's struct stays allocated: a handle may still be notified.
    if (task == NULL || task == t_self) pthread_exit(NULL);
}

void vTaskDelay(TickType_t ticks)
{
    struct timespec ts = {.tv_sec = ticks / 1000, .tv_nsec = (long)(ticks % 1000) * 1000000};
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
    }
}

TickType_t xTaskGetTickCount(void)
{
    return (TickType_t)(esp_timer_get_time() / 1000);
}

TaskHandle_t xTaskGetCurrentTaskHandle(void)
{
    if (!t_self) t_self = task_new();
    return t_self;
}

uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait)
{
    struct m17_task *t = xTaskGetCurrentTaskHandle();
    struct timespec until = deadline(wait);
    pthread_mutex_lock(&t->mu);
    while (!t->notify && wait) {
        int rc = wait == portMAX_DELAY ? pthread_cond_wait(&t->cv, &t->mu)
                                       : pthread_cond_timedwait(&t->cv, &t->mu, &until);
        if (rc == ETIMEDOUT) break;
    }
    uint32_t v = t->notify;
    if (v) t->notify = clear ? 0 : v - 1;
    pthread_mutex_unlock(&t->mu);
    return v;
}

BaseType_t xTaskNotifyGive(TaskHandle_t t)
{
    if (!t) return pdFAIL;
    pthread_mutex_lock(&t->mu);
    t->notify++;
    pthread_cond_signal(&t->cv);
    pthread_mutex_unlock(&t->mu);
    return pdPASS;
}

static SemaphoreHandle_t sem_new(unsigned count)
{
    struct m17_sem *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    pthread_mutex_init(&s->mu, NULL);
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&s->cv, &ca);
    pthread_condattr_destroy(&ca);
    s->count = count;
    return s;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    return sem_new(1);
}

SemaphoreHandle_t xSemaphoreCreateBinary(void)
{
    return sem_new(0);
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait)
{
    if (!s) return pdFALSE;
    struct timespec until = deadline(wait);
    pthread_mutex_lock(&s->mu);
    while (!s->count && wait) {
        int rc = wait == portMAX_DELAY ? pthread_cond_wait(&s->cv, &s->mu)
                                       : pthread_cond_timedwait(&s->cv, &s->mu, &until);
        if (rc == ETIMEDOUT) break;
    }
    BaseType_t ok = s->count ? pdTRUE : pdFALSE;
    if (ok) s->count--;
    pthread_mutex_unlock(&s->mu);
    return ok;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t s)
{
    if (!s) return pdFALSE;
    pthread_mutex_lock(&s->mu);
    BaseType_t ok = s->count ? pdFALSE : pdTRUE;
    s->count = 1;
    pthread_cond_signal(&s->cv);
    pthread_mutex_unlock(&s->mu);
    return ok;
}

void vSemaphoreDelete(SemaphoreHandle_t s)
{
    if (!s) return;
    pthread_cond_destroy(&s->cv);
    pthread_mutex_destroy(&s->mu);
    free(s);
}

// A ring of bytes guarded by one mutex; queues and stream buffers both use it.
typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;  // signalled on every change
    uint8_t *buf;
    size_t size, head, fill;
} ring_t;

static bool ring_init(ring_t *r, size_t size)
{
    r->buf = malloc(size ? size : 1);
    if (!r->buf) return false;
    r->size = size;
    r->head = r->fill = 0;
    pthread_mutex_init(&r->mu, NULL);
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&r->cv, &ca);
    pthread_condattr_destroy(&ca);
    return true;
}

static void ring_free(ring_t *r)
{
    pthread_cond_destroy(&r->cv);
    pthread_mutex_destroy(&r->mu);
    free(r->buf);
}

// Waits, with r->mu held, until ready(r, n) or the timeout.
static bool ring_wait(ring_t *r, bool (*ready)(ring_t *, size_t), size_t n, TickType_t wait)
{
    struct timespec until = deadline(wait);
    while (!ready(r, n)) {
        if (!wait) return false;
        int rc = wait == portMAX_DELAY ? pthread_cond_wait(&r->cv, &r->mu)
                                       : pthread_cond_timedwait(&r->cv, &r->mu, &until);
        if (rc == ETIMEDOUT) return ready(r, n);
    }
    return true;
}

static bool ring_has_room(ring_t *r, size_t n)
{
    return r->size - r->fill >= n;
}

static bool ring_has_data(ring_t *r, size_t n)
{
    return r->fill >= n;
}

static void ring_put(ring_t *r, const uint8_t *data, size_t n)
{
    for (size_t i = 0; i < n; i++) r->buf[(r->head + r->fill + i) % r->size] = data[i];
    r->fill += n;
    pthread_cond_broadcast(&r->cv);
}

static void ring_get(ring_t *r, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) out[i] = r->buf[(r->head + i) % r->size];
    r->head = (r->head + n) % r->size;
    r->fill -= n;
    pthread_cond_broadcast(&r->cv);
}

struct m17_queue {
    ring_t ring;
    size_t item;
};

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size)
{
    struct m17_queue *q = calloc(1, sizeof(*q));
    if (!q || !item_size || !ring_init(&q->ring, (size_t)length * item_size)) {
        free(q);
        return NULL;
    }
    q->item = item_size;
    return q;
}

BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    if (!q) return pdFAIL;
    pthread_mutex_lock(&q->ring.mu);
    bool ok = ring_wait(&q->ring, ring_has_room, q->item, wait);
    if (ok) ring_put(&q->ring, item, q->item);
    pthread_mutex_unlock(&q->ring.mu);
    return ok ? pdPASS : pdFAIL;
}

BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    if (!q) return pdFALSE;
    pthread_mutex_lock(&q->ring.mu);
    bool ok = ring_wait(&q->ring, ring_has_data, q->item, wait);
    if (ok) ring_get(&q->ring, item, q->item);
    pthread_mutex_unlock(&q->ring.mu);
    return ok ? pdTRUE : pdFALSE;
}

void vQueueDelete(QueueHandle_t q)
{
    if (!q) return;
    ring_free(&q->ring);
    free(q);
}

struct m17_stream {
    ring_t ring;
    size_t trigger;
};

StreamBufferHandle_t xStreamBufferCreate(size_t size, size_t trigger)
{
    struct m17_stream *s = calloc(1, sizeof(*s));
    if (!s || !ring_init(&s->ring, size)) {
        free(s);
        return NULL;
    }
    s->trigger = trigger ? trigger : 1;
    return s;
}

size_t xStreamBufferSend(StreamBufferHandle_t s, const void *data, size_t len, TickType_t wait)
{
    if (!s) return 0;
    pthread_mutex_lock(&s->ring.mu);
    ring_wait(&s->ring, ring_has_room, len < s->ring.size ? len : s->ring.size, wait);
    size_t room = s->ring.size - s->ring.fill;
    size_t n = len < room ? len : room;
    ring_put(&s->ring, data, n);
    pthread_mutex_unlock(&s->ring.mu);
    return n;
}

size_t xStreamBufferReceive(StreamBufferHandle_t s, void *out, size_t len, TickType_t wait)
{
    if (!s || !len) return 0;
    pthread_mutex_lock(&s->ring.mu);
    size_t want = s->trigger < len ? s->trigger : len;
    ring_wait(&s->ring, ring_has_data, want, wait);
    size_t n = s->ring.fill < len ? s->ring.fill : len;
    ring_get(&s->ring, out, n);
    pthread_mutex_unlock(&s->ring.mu);
    return n;
}

size_t xStreamBufferBytesAvailable(StreamBufferHandle_t s)
{
    if (!s) return 0;
    pthread_mutex_lock(&s->ring.mu);
    size_t n = s->ring.fill;
    pthread_mutex_unlock(&s->ring.mu);
    return n;
}

void vStreamBufferDelete(StreamBufferHandle_t s)
{
    if (!s) return;
    ring_free(&s->ring);
    free(s);
}
