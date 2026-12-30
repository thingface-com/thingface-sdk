/* The tables of a schema as `devui schema gen --c` writes them, against the ones of `--rust` in memory: with the offsets that
 * each compiler gave to its own structs. SCHEMA is the schema's name, and HEADER its file. */
#include HEADER

#define JOIN_(a, b) a##b
#define JOIN(a, b) JOIN_(a, b)
#define OF(what) JOIN(SCHEMA, what)

/* Where they are first different, as a line of this file and a position; 0: nowhere. */
#define SAME(x, i)                                         \
    do {                                                   \
        if (a->x != b->x) {                                \
            return (int)(__LINE__ * 1000 + (int)(i));      \
        }                                                  \
    } while (0)

static int same_values(const devui_schema_value_t *a, const devui_schema_value_t *b, unsigned i)
{
    SAME(min, i);
    SAME(max, i);
    SAME(tolerance, i);
    SAME(offset, i);
    SAME(has, i);
    SAME(size, i);
    SAME(type, i);
    SAME(flags, i);
    SAME(decimals, i);
    SAME(set, i);
    SAME(from, i);
    return 0;
}

static int same_group(const devui_schema_t *a, const devui_schema_t *b, unsigned first, unsigned count)
{
    unsigned i;
    int r = 0;
    for (i = first; i < first + count && r == 0; i++) {
        r = same_values(a->values + i, b->values + i, i);
        if (r == 0 && a->values[i].type == DEVUI_CT_LIST) {
            const devui_schema_list_t *const x = a->lists + a->values[i].min, *const y = b->lists + b->values[i].min;
            if (x->first != y->first || x->stride != y->stride || x->count_at != y->count_at || x->items != y->items) {
                return (int)(__LINE__ * 1000 + (int)i);
            }
            r = same_group(a, b, x->first, x->items);
        }
    }
    return r;
}

static int same_contract(const devui_contract_t *a, const devui_contract_t *b)
{
    unsigned i;
    SAME(field_count, 0);
    SAME(version, 0);
    SAME(state_size, 0);
    SAME(sample_max, 0);
    SAME(sample_variable, 0);
    SAME(history_only, 0);
    SAME(history_app, 0);
    SAME(work_size, 0);
    SAME(history_size, 0);
    if (strcmp(a->name, b->name) != 0 || memcmp(a->hash, b->hash, 32) != 0 || memcmp(&a->rates, &b->rates, sizeof a->rates) != 0) {
        return __LINE__ * 1000;
    }
    for (i = 0; i < a->field_count; i++) {
        SAME(fields[i].offset, i);
        SAME(fields[i].tolerance, i);
        SAME(fields[i].scale, i);
        SAME(fields[i].max, i);
        SAME(fields[i].type, i);
        SAME(fields[i].flags, i);
    }
    return 0;
}

static int same_schema(const devui_schema_t *a, const devui_schema_t *b)
{
    unsigned i;
    int r;
    SAME(version, 0);
    SAME(field_count, 0);
    SAME(action_count, 0);
    SAME(screen_count, 0);
    SAME(set_count, 0);
    SAME(history_only, 0);
    SAME(codec, 0);
    if (strcmp(a->name, b->name) != 0 || memcmp(a->hash, b->hash, 32) != 0) {
        return __LINE__ * 1000;
    }
    r = same_group(a, b, 0, a->field_count);
    for (i = 0; i < a->action_count && r == 0; i++) {
        SAME(actions[i].timeout, i);
        SAME(actions[i].params, i);
        SAME(actions[i].returns, i);
        SAME(actions[i].params_size, i);
        SAME(actions[i].param_count, i);
        SAME(actions[i].return_count, i);
        SAME(actions[i].to, i);
        SAME(actions[i].role, i);
        SAME(actions[i].from, i);
        SAME(actions[i].flags, i);
        r = same_group(a, b, a->actions[i].params, a->actions[i].param_count);
        r = r != 0 ? r : same_group(a, b, a->actions[i].returns, a->actions[i].return_count);
    }
    return r;
}

int OF(_tables)(const devui_thing_contract_t *rust)
{
    const devui_thing_def_t *const a = OF(_contract).def, *const b = rust->def;
    int r = same_contract(&OF(_contract).contract, &rust->contract);
    r = r != 0 ? r : same_schema(&a->schema, &b->schema);
    if (r != 0) {
        return r;
    }
    SAME(queue_size, 0);
    SAME(state_size, 0);
    SAME(counts, 0);
    SAME(reader, 0);
    return (a->queue == NULL) != (b->queue == NULL) || (a->later == NULL) != (b->later == NULL) || (a->once == NULL) != (b->once == NULL)
               ? __LINE__ * 1000
               : 0;
}
