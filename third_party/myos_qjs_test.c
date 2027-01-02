#include <stdio.h>
#include <stdint.h>
#include "quickjs/quickjs.h"

int main(void) {
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue val = JS_Eval(ctx, "2 + 40", 6, "<test>", JS_EVAL_TYPE_GLOBAL);
    int32_t res = 0;
    JS_ToInt32(ctx, &res, val);
    JS_FreeValue(ctx, val);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    if (res != 42) { fprintf(stderr, "FAIL: res=%d\n", res); return 1; }
    printf("PASS: QuickJS evaluated '2 + 40' -> %d\n", res);
    return 0;
}
