#include "dw_mbox.h"
#include <string.h>

int dw_mbox_put(dw_mbox *m, uint8_t cmd, const uint8_t *payload, uint16_t len)
{
    if (len > DW_MBOX_CAP || (len && !payload)) {
        DW_ADD_RELAXED(&m->oversize_drops, 1u);
        return -2;
    }
    if (DW_LOAD_ACQ(&m->full)) {
        DW_ADD_RELAXED(&m->busy_drops, 1u);
        return -1;
    }
    m->cmd = cmd;
    m->len = len;
    if (len) {
        memcpy(m->data, payload, len);
    }
    DW_ADD_RELAXED(&m->accepted, 1u);
    DW_STORE_REL(&m->full, 1); /* publish after the payload */
    return 0;
}

int dw_mbox_get(dw_mbox *m, uint8_t *cmd, const uint8_t **data, uint16_t *len)
{
    if (!DW_LOAD_ACQ(&m->full)) {
        return 0;
    }
    *cmd = m->cmd;
    *len = m->len;
    *data = m->data;
    return 1;
}

void dw_mbox_release(dw_mbox *m)
{
    DW_STORE_REL(&m->full, 0); /* after the consumer finished with data */
}
