/* CareOS apps/qa_web.inc -- headless browser QA (make QA_WEB=1; never shipped).
 *
 * Included by app_browser.c. With qa/next/vbox-web.sh the build opens the
 * browser at QA_WEB_URL after the auto-login, then every few seconds writes the
 * page's state to the serial port ("[qa-web] ..."), clicks the first element
 * matching QA_WEB_CLICK once it is on screen, and types QA_WEB_TYPE into what
 * that click focused. VirtualBox saves the serial port to a file and takes
 * screenshots, so a real-speed run needs no keyboard or mouse.
 * apps/qa_web_cfg.h (written by the script) defines the three strings. */
#include "qa_web_cfg.h"

typedef struct { web_page_t *pg; const char *src; char *out; size_t cap; } qa_eval_t;
static void qa_eval_cb(void *a) { qa_eval_t *e = a; web_page_eval(e->pg, e->src, e->out, e->cap); }
static void qa_eval(web_page_t *pg, const char *src, char *out, size_t cap) {
    qa_eval_t e = { pg, src, out, cap };
    out[0] = 0;
    browser_js_call(qa_eval_cb, &e);
}

/* What the log line says about the page: generic, plus YouTube's player. */
static const char QA_PROBE[] =
    "(function(){var r=[];function T(n,f){try{r.push(n+'='+f())}catch(e){r.push(n+'!'+e)}}"
    "T('url',function(){return location.href.slice(0,80)});T('rs',function(){return document.readyState});"
    "T('els',function(){return document.querySelectorAll('*').length});"
    "T('focus',function(){var a=document.activeElement;return a?a.tagName+'.'+String(a.className).slice(0,30)+(a.isContentEditable?'[ce]':''):'-'});"
    "T('mp',function(){var m=document.getElementById('movie_player');if(!m)return '-';var b=m.getBoundingClientRect();"
    "return m.parentNode.id+' '+Math.round(b.width)+'x'+Math.round(b.height)+' st='+(m.getPlayerState?m.getPlayerState():'?')});"
    "T('vid',function(){var v=document.querySelector('video');if(!v)return '-';return 'rs'+v.readyState+(v.paused?' paused':' playing')+' t='+v.currentTime.toFixed(1)+'/'+(v.duration||0).toFixed(0)+(v.error?' err'+v.error.code:'')});"
    "T('text',function(){return JSON.stringify((document.body&&document.body.innerText||'').replace(/\\s+/g,' ').slice(0,90))});"
    "return r.join(' ')})()";

/* Same text as qa/next/bench.js: a compute loop, then many small objects. */
static const char QA_BENCH[] =
    "(function(){var t0=Date.now(),s=0;for(var i=0;i<20000000;i++)s=(s+i*7)%1000003;var t1=Date.now();"
    "var a=[];for(var j=0;j<300000;j++)a.push({x:j,y:'k'+j});var t2=Date.now();a=null;"
    "var str='';for(var k=0;k<200000;k++)str+='ab';var t3=Date.now();"
    "return 'compute='+(t1-t0)+'ms alloc='+(t2-t1)+'ms string='+(t3-t2)+'ms s='+s+' len='+str.length})()";

#ifndef QA_PROBE_MS
#define QA_PROBE_MS 3000u
#endif
static u32 g_qa_updates;   /* scripted rebuilds swapped in (app_browser_tick) */
static void qa_web_tick(window_t *w) {
    static u32 t_last, t_click;
    static bool clicked, typed;
    if (!w->browser_page || w->browser_loading) return;
    u32 now = timer_ms();
    char out[1024];
    static bool benched;
    if (!benched) {   /* raw script speed, to compare with the host renderer */
        qa_eval(w->browser_page, QA_BENCH, out, sizeof out);
        if (kstrncmp(out, "(no scripts)", 12)) {         /* wait for the scripted build */
            benched = true;
            serial_write("[qa-web] bench "); serial_write(out); serial_write("\n");
            /* the inline script around any location.reload(), and the cookies the page sees */
            qa_eval(w->browser_page, "(function(){var r=[];[].forEach.call(document.querySelectorAll('script:not([src])'),function(s,i){var t=s.textContent,k=t.indexOf('reload');if(k>=0)r.push('#'+i+' len'+t.length+' @'+k+': '+t.slice(Math.max(0,k-700),k+150))});return 'cookies='+document.cookie.slice(0,200)+' || '+r.join(' || ').slice(0,1800)})()", out, sizeof out);
            serial_write("[qa-web] dump "); serial_write(out); serial_write("\n");
        }
    }
    if ((u32)(now - t_last) >= QA_PROBE_MS) {
        t_last = now;
        qa_eval(w->browser_page, QA_PROBE, out, sizeof out);
        serial_write("[qa-web] "); serial_write(out); serial_write("\n");
        { extern char g_net_diag[];
          char m[512]; ksprintf(m, "[qa-web] title=\"%s\" url=%s status=%s net=%s diag=%s\n", w->browser_title, w->browser_url, g_status, net_last_error(), g_net_diag);
          serial_write(m); }
        { char m[256]; media_status_t ms; media_status(&ms);
          ksprintf(m, "[qa-web] media active=%d loading=%d pos=%u/%u mse=%d err=%s updates=%u\n",
                   ms.active, ms.loading, ms.pos_s, ms.len_s, ms.mse, ms.error, g_qa_updates);
          serial_write(m); }
    }
    static int nclicks;
    bool again = false;            /* a page video still paused 8 s after a click: click again, as a person would */
    if (clicked && nclicks < 4 && (u32)(now - t_click) >= 8000u) {
        qa_eval(w->browser_page, "(function(){var v=document.querySelector('video');return v&&v.paused?'1':''})()", out, sizeof out);
        again = out[0] == '1';
        if (!again) t_click = now;
    }
    if (QA_WEB_CLICK[0] && ((!clicked && (u32)(now - t_click) >= 2000u) || again)) {
        t_click = now;
        char src[512];
        ksprintf(src, "(function(){var e=document.querySelector(%s);if(!e)return '';var b=e.getBoundingClientRect();"
                      "if(b.width<2||b.height<2)return '';return Math.round(b.left+b.width/2)+','+Math.round(b.top+b.height/2)})()", QA_WEB_CLICK_JS);
        qa_eval(w->browser_page, src, out, sizeof out);
        int x = 0, y = 0;
        const char *p = out;
        while (*p >= '0' && *p <= '9') x = x * 10 + (*p++ - '0');
        if (*p == ',') { p++; while (*p >= '0' && *p <= '9') y = y * 10 + (*p++ - '0'); }
        if (*p == 0 && p != out) {
            char abs[1024], m[160];
            qa_eval(w->browser_page, "__weave.debugClicks=true", m, sizeof m);
            int r = engine_click(w->browser_page, x, y + w->browser_scroll, abs, sizeof abs);
            ksprintf(m, "[qa-web] clicked %s at %d,%d -> %d\n", QA_WEB_CLICK, x, y, r);
            serial_write(m);
            ksprintf(src, "(function(){var e=document.elementFromPoint(%d,%d),r=[];for(var i=0;i<4&&e;i++,e=e.parentNode)r.push(e.tagName+'.'+String(e.className).slice(0,40));return r.join(' < ')})()", x, y);
            qa_eval(w->browser_page, src, out, sizeof out);
            serial_write("[qa-web] hit "); serial_write(out); serial_write("\n");
            clicked = true; nclicks++;
            w->bview_valid = false;
            if (r == WEB_ACT_NAVIGATE) app_browser_navigate(w, abs);
        }
    }
    if (clicked && !typed && QA_WEB_TYPE[0] && (u32)(now - t_click) >= 1500u) {
        typed = true;
        char abs[1024];
        for (const char *c = QA_WEB_TYPE; *c; c++)          /* '|' stands for Enter */
            engine_key(w->browser_page, *c == '|' ? (u32)WEB_KEY_ENTER : (u8)*c, abs, sizeof abs);
        w->bview_valid = false;
        serial_write("[qa-web] typed\n");
        /* what is listening around the focused field: its form, a submit button, key handlers */
        qa_eval(w->browser_page, "(function(){var a=document.activeElement,r=[];r.push('active='+(a&&a.tagName)+' val='+JSON.stringify(a&&a.value||'').slice(0,40));"
            "r.push('form='+(a&&a.form?('action='+a.form.getAttribute('action')+' method='+a.form.method):'none'));"
            "for(var e=a,d=0;e&&d<8;e=e.parentNode,d++){var l=e.__l?Object.keys(e.__l).join(','):'';if(l)r.push(d+':'+e.tagName+'['+l+']');}"
            "var g=window.__l?Object.keys(window.__l).join(','):'';r.push('win['+g+'] doc['+(document.__l?Object.keys(document.__l).join(','):'')+']');"
            "var b=document.querySelectorAll('button[type=submit],[data-testid*=send],button[aria-label*=end]');r.push('submits='+b.length);"
            "return r.join(' ; ')})()", out, sizeof out);
        serial_write("[qa-web] field "); serial_write(out); serial_write("\n");
    }
}
