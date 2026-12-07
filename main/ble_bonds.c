#include "ble_bonds.h"

#include "sdkconfig.h"

#if CONFIG_VOCAKEY_ENABLE_BLE

#include <string.h>

#include "ble_kbd.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "nimble/nimble_port.h"

static const char *TAG = "bonds";

/* A settings file must have room for every pairing the store keeps, and for
 * every subscription of one; and the client features are one byte. */
_Static_assert(CONFIG_BT_NIMBLE_MAX_BONDS <= BONDS_MAX, "BONDS_MAX (core/bonds.h) is below the store's bonds");
_Static_assert(CONFIG_BT_NIMBLE_MAX_CCCDS <= BOND_CCCDS_MAX, "BOND_CCCDS_MAX (core/bonds.h) is below the store's");
_Static_assert(MYNEWT_VAL(BLE_GATT_CSFC_SIZE) == 1, "the client supported features are one byte in core/bonds.h");

/* How long a job may take on the host task: a few NVS writes and resolving
 * list commands, milliseconds; the host task is never that busy for long. */
#define JOB_WAIT_MS 5000

/* The one job under way, and its pairings: file scope (and in PSRAM, by
 * linker.lf), so that a job the host task runs late, after its caller gave up
 * waiting, still finds them. Then no other job ever starts (s_stuck). */
static struct {
    bool restore;
    int n;   /* export: room in pairings; restore: how many */
    int got; /* export: how many were copied out */
    int left; /* export: how many the store has that a file cannot hold */
    bond_addr_t id;
    bond_t pairings[BONDS_MAX];
    ble_bonds_result_t res;
    esp_err_t err;
} s_job;

static struct ble_npl_event s_event; /* NimBLE's own memory for it is taken once, the first time */
static SemaphoreHandle_t s_lock;     /* one job at a time */
static SemaphoreHandle_t s_done;     /* given by the host task when the job is done */
static bool s_stuck;                 /* a job did not come back: no more (under s_lock) */
/* How many times the store has been cleared since power-on (ble_bonds_clear_end):
 * written under s_lock when there is one, so that a restore checks it and
 * writes in one hold of the lock. */
static volatile uint32_t s_cleared;
static portMUX_TYPE s_init = portMUX_INITIALIZER_UNLOCKED;

static bool make_locks(void)
{
    if (s_lock != NULL) {
        return true;
    }
    SemaphoreHandle_t lock = xSemaphoreCreateMutex();
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    if (lock == NULL || done == NULL) {
        if (lock != NULL) vSemaphoreDelete(lock);
        if (done != NULL) vSemaphoreDelete(done);
        return false;
    }
    taskENTER_CRITICAL(&s_init);
    const bool mine = s_lock == NULL;
    if (mine) {
        s_done = done;
        s_lock = lock;
    }
    taskEXIT_CRITICAL(&s_init);
    if (!mine) {
        vSemaphoreDelete(lock);
        vSemaphoreDelete(done);
    }
    return true;
}

/* ------------------------------------------------------ the two shapes */

static void addr_out(const ble_addr_t *a, bond_addr_t *out)
{
    out->type = a->type == BLE_ADDR_RANDOM ? BOND_ADDR_RANDOM : BOND_ADDR_PUBLIC;
    memcpy(out->val, a->val, 6);
}

static ble_addr_t addr_in(const bond_addr_t *a)
{
    ble_addr_t out = {.type = a->type == BOND_ADDR_RANDOM ? BLE_ADDR_RANDOM : BLE_ADDR_PUBLIC};
    memcpy(out.val, a->val, 6);
    return out;
}

/* A stored key set, with only what its flags say is there. */
static void keys_out(const struct ble_store_value_sec *v, bond_keys_t *k)
{
    memset(k, 0, sizeof(*k));
    if (v->ltk_present) {
        k->flags |= BOND_F_LTK | (v->authenticated ? BOND_F_AUTH : 0) | (v->sc ? BOND_F_SC : 0);
        k->key_size = v->key_size;
        k->ediv = v->ediv;
        k->rand = v->rand_num;
        memcpy(k->ltk, v->ltk, 16);
    }
    if (v->irk_present) {
        k->flags |= BOND_F_IRK;
        memcpy(k->irk, v->irk, 16);
    }
    if (v->csrk_present) {
        k->flags |= BOND_F_CSRK;
        memcpy(k->csrk, v->csrk, 16);
        k->sign_counter = v->sign_counter;
    }
}

static void keys_in(const bond_addr_t *peer, const bond_keys_t *k, struct ble_store_value_sec *v)
{
    memset(v, 0, sizeof(*v));
    v->peer_addr = addr_in(peer);
    v->key_size = k->key_size;
    v->ediv = k->ediv;
    v->rand_num = k->rand;
    memcpy(v->ltk, k->ltk, 16);
    v->ltk_present = (k->flags & BOND_F_LTK) != 0;
    memcpy(v->irk, k->irk, 16);
    v->irk_present = (k->flags & BOND_F_IRK) != 0;
    memcpy(v->csrk, k->csrk, 16);
    v->csrk_present = (k->flags & BOND_F_CSRK) != 0;
    v->sign_counter = k->sign_counter;
    v->authenticated = (k->flags & BOND_F_AUTH) != 0;
    v->sc = (k->flags & BOND_F_SC) != 0;
}

/* ------------------------------------------- on the host task: export */

/* One of our key sets, and what goes with it: the computer's keys, its
 * subscriptions, its client features. */
static int export_one(int obj_type, union ble_store_value *val, void *arg)
{
    (void)obj_type;
    (void)arg;
    if (s_job.got >= s_job.n) {
        return 1; /* full: stop */
    }
    const ble_addr_t peer = val->sec.peer_addr;
    bond_t *b = &s_job.pairings[s_job.got];
    memset(b, 0, sizeof(*b));
    addr_out(&peer, &b->peer);
    keys_out(&val->sec, &b->ours);

    struct ble_store_key_sec ks = {.peer_addr = peer};
    struct ble_store_value_sec theirs;
    if (ble_store_read_peer_sec(&ks, &theirs) != 0) {
        ESP_LOGW(TAG, "a pairing without the computer's keys: not exported");
        s_job.left++;
        return 0;
    }
    keys_out(&theirs, &b->theirs);

    struct ble_store_key_cccd kc = {.peer_addr = peer};
    struct ble_store_value_cccd cccd;
    for (kc.idx = 0; b->n_cccds < BOND_CCCDS_MAX && ble_store_read_cccd(&kc, &cccd) == 0; kc.idx++) {
        b->cccds[b->n_cccds++] = (bond_cccd_t){
            .handle = cccd.chr_val_handle, .flags = cccd.flags, .value_changed = cccd.value_changed};
    }

    struct ble_store_key_csfc kf = {.peer_addr = peer};
    struct ble_store_value_csfc csfc;
    if (ble_store_read_csfc(&kf, &csfc) == 0) {
        b->has_csfc = true;
        b->csfc = csfc.csfc[0];
    }

    if (!bond_valid(b)) {
        ESP_LOGW(TAG, "a pairing a settings file cannot hold: not exported");
        s_job.left++;
        return 0;
    }
    s_job.got++;
    return 0;
}

/* ------------------------------------------ on the host task: restore */

/* Refuses to make room: the store's own answer to a full store
 * (ble_store_util_status_rr) unpairs the oldest computer, and a restore must
 * never take a pairing away. The counts are checked first, so this is a
 * backstop. */
static int no_eviction(struct ble_store_status_event *event, void *arg)
{
    (void)arg;
    return event->event_code == BLE_STORE_EVENT_OVERFLOW ? BLE_HS_ESTORE_CAP : 0;
}

static int count(int obj_type)
{
    int n = 0;
    return ble_store_util_count(obj_type, &n) == 0 ? n : INT32_MAX / 2;
}

static void restore_one(const bond_t *b)
{
    const ble_addr_t peer = addr_in(&b->peer);
    struct ble_store_key_sec ks = {.peer_addr = peer};
    struct ble_store_value_sec v;
    if (ble_store_read_our_sec(&ks, &v) == 0) {
        s_job.res.kept++;
        return;
    }
    /* Pieces of an old pairing without our keys: no pairing at all (the LTK
     * is ours), so they go, before they are counted. */
    if (ble_store_read_peer_sec(&ks, &v) == 0) {
        (void)ble_store_util_delete_peer(&peer);
    }
    if (count(BLE_STORE_OBJ_TYPE_OUR_SEC) >= CONFIG_BT_NIMBLE_MAX_BONDS ||
        count(BLE_STORE_OBJ_TYPE_PEER_SEC) >= CONFIG_BT_NIMBLE_MAX_BONDS ||
        count(BLE_STORE_OBJ_TYPE_CCCD) + b->n_cccds > CONFIG_BT_NIMBLE_MAX_CCCDS ||
        (b->has_csfc && count(BLE_STORE_OBJ_TYPE_CSFC) >= CONFIG_BT_NIMBLE_MAX_BONDS)) {
        s_job.res.no_room++;
        return;
    }

    /* The computer's keys first: writing them also puts its IRK into the
     * controller's resolving list (ble_store_write_peer_sec), so that its
     * private addresses resolve to the identity the pairing is stored under.
     * Our keys last: the pairing counts (and advertising changes) once they
     * are there. */
    int rc = 0;
    keys_in(&b->peer, &b->theirs, &v);
    rc = ble_store_write_peer_sec(&v);
    for (int i = 0; rc == 0 && i < b->n_cccds; i++) {
        const struct ble_store_value_cccd c = {
            .peer_addr = peer,
            .chr_val_handle = b->cccds[i].handle,
            .flags = b->cccds[i].flags,
            .value_changed = b->cccds[i].value_changed,
        };
        rc = ble_store_write_cccd(&c);
    }
    if (rc == 0 && b->has_csfc) {
        struct ble_store_value_csfc f = {.peer_addr = peer};
        f.csfc[0] = b->csfc;
        rc = ble_store_write_csfc(&f);
    }
    if (rc == 0) {
        keys_in(&b->peer, &b->ours, &v);
        rc = ble_store_write_our_sec(&v);
    }
    memset(&v, 0, sizeof(v)); /* it held a key */
    if (rc != 0) {
        ESP_LOGE(TAG, "the store refused a pairing (%d); nothing of it kept", rc);
        (void)ble_store_util_delete_peer(&peer);
        s_job.res.failed++;
        return;
    }
    s_job.res.restored++;
}

/* ------------------------------------------------------------ the jobs */

static void run_job(struct ble_npl_event *ev)
{
    (void)ev;
    if (s_job.restore) {
        ble_store_status_fn *was = ble_hs_cfg.store_status_cb;
        ble_hs_cfg.store_status_cb = no_eviction;
        for (int i = 0; i < s_job.n; i++) {
            restore_one(&s_job.pairings[i]);
        }
        ble_hs_cfg.store_status_cb = was;
    } else {
        s_job.got = 0;
        (void)ble_store_iterate(BLE_STORE_OBJ_TYPE_OUR_SEC, export_one, NULL);
    }
    xSemaphoreGive(s_done);
}

/* Runs s_job on the host task, and waits for it; under s_lock. */
static esp_err_t on_host(void)
{
    if (s_stuck) {
        return ESP_ERR_TIMEOUT;
    }
    (void)xSemaphoreTake(s_done, 0); /* nothing stale */
    ble_npl_event_init(&s_event, run_job, NULL);
    ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_event);
    if (xSemaphoreTake(s_done, pdMS_TO_TICKS(JOB_WAIT_MS)) != pdTRUE) {
        s_stuck = true;
        ESP_LOGE(TAG, "the Bluetooth host did not answer");
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

bool ble_bonds_identity(bond_addr_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!ble_hs_synced()) {
        return false;
    }
    /* As the security manager tells a computer who we are when it pairs: the
     * public address if there is one, else the random static one. */
    if (ble_hs_id_copy_addr(BLE_ADDR_PUBLIC, out->val, NULL) == 0) {
        out->type = BOND_ADDR_PUBLIC;
        return true;
    }
    if (ble_hs_id_copy_addr(BLE_ADDR_RANDOM, out->val, NULL) == 0) {
        out->type = BOND_ADDR_RANDOM;
        return true;
    }
    memset(out, 0, sizeof(*out));
    return false;
}

int ble_bonds_export(bond_t *out, int max, int *left)
{
    *left = 0;
    if (!ble_hs_synced() || !make_locks()) {
        return -1;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_stuck) { /* a job the host task may still run reads s_job: leave it be */
        xSemaphoreGive(s_lock);
        return -1;
    }
    memset(&s_job, 0, sizeof(s_job));
    s_job.n = max < BONDS_MAX ? max : BONDS_MAX;
    int got = -1;
    if (on_host() == ESP_OK) {
        got = s_job.got;
        *left = s_job.left;
        memcpy(out, s_job.pairings, sizeof(bond_t) * (size_t)got);
    }
    if (!s_stuck) {
        memset(&s_job, 0, sizeof(s_job)); /* it held keys */
    }
    xSemaphoreGive(s_lock);
    return got;
}

esp_err_t ble_bonds_restore(const bond_addr_t *id, const bond_t *bonds, int n, uint32_t cleared,
                            ble_bonds_result_t *res)
{
    memset(res, 0, sizeof(*res));
    bond_addr_t mine;
    if (!ble_bonds_identity(&mine) || !make_locks()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!bond_addr_equal(id, &mine)) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_stuck) { /* as in ble_bonds_export */
        xSemaphoreGive(s_lock);
        return ESP_ERR_TIMEOUT;
    }
    if (s_cleared != cleared) { /* forgotten since the save: the later wins */
        xSemaphoreGive(s_lock);
        ESP_LOGW(TAG, "the pairings were forgotten after the save that brought them: not restored");
        return ESP_ERR_INVALID_STATE;
    }
    memset(&s_job, 0, sizeof(s_job));
    s_job.restore = true;
    s_job.n = 0;
    for (int i = 0; i < n && s_job.n < BONDS_MAX; i++) {
        if (bond_valid(&bonds[i])) {
            s_job.pairings[s_job.n++] = bonds[i];
        }
    }
    const int tried = s_job.n;
    const esp_err_t err = on_host();
    *res = s_job.res;
    if (!s_stuck) {
        memset(&s_job, 0, sizeof(s_job));
    }
    xSemaphoreGive(s_lock);
    /* Any write or delete of a computer's keys touches the resolving list,
     * which stops advertising: a restore that came to nothing in the end (a
     * pairing refused halfway and taken out again, the pieces of an old one
     * cleared away) may have stopped it as surely as one that restored. */
    if (err == ESP_OK && tried > 0) {
        ble_kbd_bonds_changed();
    }
    ESP_LOGI(TAG, "pairings from a settings file: %d restored, %d kept, %d without room, %d refused",
             res->restored, res->kept, res->no_room, res->failed);
    return err;
}

uint32_t ble_bonds_cleared(void)
{
    return s_cleared;
}

bool ble_bonds_clear_begin(void)
{
    if (!make_locks()) {
        return false; /* then no export or restore can run either */
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    return true;
}

void ble_bonds_clear_end(bool held)
{
    s_cleared = s_cleared + 1;
    if (held) {
        xSemaphoreGive(s_lock);
    }
}

#else /* !CONFIG_VOCAKEY_ENABLE_BLE */

#include <string.h>

uint32_t ble_bonds_cleared(void)
{
    return 0;
}

bool ble_bonds_clear_begin(void)
{
    return false;
}

void ble_bonds_clear_end(bool held)
{
    (void)held;
}

bool ble_bonds_identity(bond_addr_t *out)
{
    memset(out, 0, sizeof(*out));
    return false;
}

int ble_bonds_export(bond_t *out, int max, int *left)
{
    (void)out;
    (void)max;
    *left = 0;
    return -1;
}

esp_err_t ble_bonds_restore(const bond_addr_t *id, const bond_t *bonds, int n, uint32_t cleared,
                            ble_bonds_result_t *res)
{
    (void)id;
    (void)cleared;
    (void)bonds;
    (void)n;
    memset(res, 0, sizeof(*res));
    return ESP_ERR_INVALID_STATE;
}

#endif
