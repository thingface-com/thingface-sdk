/* The tables of a schema as text, the same for the ones test_schema.c lays out from the `canon` and for the generated ones. */
#ifndef DEVUI_TEST_THING_TABLES_H
#define DEVUI_TEST_THING_TABLES_H

#include <stdio.h>

#include "devui/devui_schema.h"

static void print_values(const devui_schema_t *s, uint32_t from, uint32_t count)
{
    for (uint32_t i = from; i < from + count; i++) {
        const devui_schema_value_t *v = &s->values[i];
        printf("value %u: %x %x %x %u %u %u %u %x %u %u %u\n", (unsigned)i, (unsigned)v->min, (unsigned)v->max, (unsigned)v->tolerance, v->offset,
               v->has, v->size, v->type, v->flags, v->decimals, v->set, v->from);
    }
    for (uint32_t i = from; i < from + count; i++) {
        if (s->values[i].type == DEVUI_CT_LIST) { /* a list has none inside: only one more level */
            const devui_schema_list_t *l = &s->lists[s->values[i].min];
            printf("list %u: %u %u %u %u\n", (unsigned)s->values[i].min, l->first, l->stride, l->count_at, l->items);
            print_values(s, l->first, l->items);
        }
    }
}

static void print_tables(const devui_schema_t *s, uint32_t state_size)
{
    printf("schema %s %u state %u fields %u actions %u screen %u set %u history_only %d hash ", s->name, (unsigned)s->version, (unsigned)state_size,
           s->field_count, s->action_count, s->screen_count, s->set_count, s->history_only);
    for (int i = 0; i < 32; i++) {
        printf("%02x", s->hash[i]);
    }
    printf("\n");
    for (uint32_t i = 0; i < s->action_count; i++) {
        const devui_schema_action_t *a = &s->actions[i];
        printf("action %u: %u %u %u %u %u %u %u %u %u %u\n", (unsigned)i, (unsigned)a->timeout, a->params, a->returns, a->params_size,
               a->param_count, a->return_count, a->to, a->role, a->from, a->flags);
    }
    print_values(s, 0, s->field_count);
    for (uint32_t i = 0; i < s->action_count; i++) {
        print_values(s, s->actions[i].params, s->actions[i].param_count);
        print_values(s, s->actions[i].returns, s->actions[i].return_count);
    }
    printf("codec %d\nend\n", s->codec != NULL);
}

#endif
