/* The generated tables of one schema, printed (tables.h) and given to the engine of the screen. test_devui_thing.py compiles it
 * as C and as C++, with the header in SCHEMA and the name of the contract in CONTRACT. */
#include SCHEMA

#include "devui_test.h"
#include "tables.h"

#ifdef __cplusplus
using namespace GENERATED;
#endif

int main(void)
{
    static devui_contract_engine_t engine;
    const devui_contract_t *c = &CONTRACT.contract;
    const devui_schema_t *s = &CONTRACT.def->schema;
    print_tables(s, CONTRACT.def->state_size);
    CHECK(devui_contract_init(&engine, c, 7, 0, 0));
    CHECK(c->state_size == CONTRACT.def->state_size && c->field_count == s->field_count && c->version == s->version);
    CHECK(memcmp(c->hash, s->hash, 32) == 0 && strcmp(c->name, s->name) == 0);
    for (uint32_t i = 0; i < c->field_count; i++) { /* the same fields, in the two tables */
        const devui_contract_field_t *f = &c->fields[i];
        const devui_schema_value_t *v = &s->values[i];
        const uint8_t both = DEVUI_CF_SCREEN | DEVUI_CF_HISTORY | DEVUI_CF_URGENT;
        uint32_t scale = 1;
        for (uint32_t k = 0; k < v->decimals; k++) {
            scale *= 10;
        }
        if (v->type == DEVUI_CT_LIST) { /* there, all of it: its quantity too, and nothing of the next field */
            const devui_schema_list_t *l = &s->lists[v->min];
            const uint32_t start = (v->flags & DEVUI_CF_FIXED) != 0 ? v->offset : l->count_at;
            CHECK(f->type == v->type && f->offset == start && f->max == 0 && f->tolerance == 0 && s->codec == devui_schema_lists);
            CHECK(f->scale >= v->offset - start + v->size * (uint32_t)l->stride && f->scale < v->offset - start + v->size * (uint32_t)l->stride + 8u);
        } else {
            CHECK(f->offset == v->offset && f->type == v->type && f->max == v->size && f->tolerance == v->tolerance && f->scale == scale);
        }
        CHECK((f->flags & both) == (v->flags & both));
        CHECK(((f->flags & DEVUI_CF_NULL) != 0) == (v->type == DEVUI_CT_DECIMAL || v->type == DEVUI_CT_DECIMAL32));
    }
    return devui_test_failures == 0 ? 0 : 1;
}
