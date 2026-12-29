#include <assert.h>
#include <stddef.h>
#include "../../mosaico_display_memory.h"

static struct
{
    size_t count;
    size_t size;
    unsigned caps;
    int calls;
    void *result;
} s_fixture;

void *heap_caps_calloc(size_t count, size_t size, unsigned caps)
{
    s_fixture.count = count;
    s_fixture.size = size;
    s_fixture.caps = caps;
    s_fixture.calls++;
    return s_fixture.result;
}

static void _display_reset_fixture(void *result)
{
    s_fixture.count = 0;
    s_fixture.size = 0;
    s_fixture.caps = 0;
    s_fixture.calls = 0;
    s_fixture.result = result;
}

int main(void)
{
    unsigned char storage[64];
    const unsigned expected_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;

    /* Single element keeps count and size distinct. */
    _display_reset_fixture(storage);
    void *single = calloc(1, 32);
    assert(single == storage);
    assert(s_fixture.calls == 1);
    assert(s_fixture.count == 1);
    assert(s_fixture.size == 32);
    assert(s_fixture.caps == expected_caps);

    /* Multi-element call does not pre-multiply size. */
    _display_reset_fixture(&storage[8]);
    void *multi = calloc(3, 16);
    assert(multi == &storage[8]);
    assert(s_fixture.calls == 1);
    assert(s_fixture.count == 3);
    assert(s_fixture.size == 16);
    assert(s_fixture.caps == expected_caps);

    /* NULL result is returned without fallback or retry. */
    _display_reset_fixture(NULL);
    void *failed = calloc(4, 8);
    assert(failed == NULL);
    assert(s_fixture.calls == 1);
    assert(s_fixture.count == 4);
    assert(s_fixture.size == 8);
    assert(s_fixture.caps == expected_caps);

    return 0;
}
