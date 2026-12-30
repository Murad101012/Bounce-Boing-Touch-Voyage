/* Each draw has at most one unfinished suffix of textured vertices.
 * Large suffixes overlap GL state setup on the main thread. No guest
 * pointers cross the queue. The GL vertex buffer is touched after join. */
static unsigned bbv_pending;

static unsigned bbv_start_vertices(GlesVert *v,unsigned n) {
    if (n<96 || !bbv_workers) {
        if (n) bbv_finish_vertices(v,n);
        return 0;
    }
    unsigned jobs=n>=192 && bbv_workers>=2 ? 2u : 1u;
    if (jobs==bbv_workers) bbv_mesh_retire();
    unsigned sent=0;
    for (unsigned i=0;i<jobs;i++) {
        unsigned len=i+1<jobs ? (n/2u)&~7u : n;
        BbvJob *j=bbv_jobs+i;
        j->vertices=v;
        j->count=len;
        if (bbv_post(j)) {
            sent|=1u<<i;
#ifdef NGA_PROFILE
            extern unsigned bbv_job_vertices;
            bbv_job_vertices+=len;
#endif
        } else {
            j->vertices=NULL;
            bbv_finish_vertices(v,len);
        }
        v+=len;
        n-=len;
    }
    return sent;
}

static void bbv_join_vertices(unsigned sent) {
    for (unsigned i=0;i<2;i++) if (sent&(1u<<i)) {
        bbv_join(bbv_jobs+i);
        bbv_jobs[i].vertices=NULL;
    }
}
