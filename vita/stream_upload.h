/* Complete RGBA frames only. A subimage on a texture still in use by
 * FluxGL can copy the old pixels before overwriting them. Redefine the
 * same object during bursts, leaving retirement of old storage to GL. */
typedef struct {
    uint64_t frame;
    uint32_t w, h;
} BbvUploadHistory;

static inline void bbv_upload_frame(BbvUploadHistory *last, uint64_t frame,
        uint32_t w, uint32_t h, const void *pixels, int resize, GLint filter) {
    int replace = resize;
#ifndef BBV_NO_STREAM_REPLACE
    replace |= (frame - last->frame == 1 && w == last->w && h == last->h &&
                (uint64_t)w * h >= 65536u);
#endif
    *last = (BbvUploadHistory){frame,w,h};
    if (replace) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    }
}
