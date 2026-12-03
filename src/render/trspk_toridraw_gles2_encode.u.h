/* Ordered packed encoding shared by reference and word-store variants, and by
 * the OS1 (28 B) and V16 (16 B) vertices: TRSPK_GLES2_VERTEX is the type and
 * TRSPK_GLES2_STORE(v, xyz, rgba) writes one untextured corner. */
void TRSPK_GLES2_ENCODER(
    const struct ToriDraw_Model* model,const int* order,uint32_t count,
    const float* world_xyz,TRSPK_GLES2_VERTEX* out)
{
    static const float zero_xyz[3]={0.0f,0.0f,0.0f};
    assert(!model->face_textures);
    for(uint32_t i=0;i<count;i++,out+=3) {
        uint32_t f=(uint32_t)order[i];
        if(f>=(uint32_t)model->face_count) {
            for(unsigned k=0;k<3;k++)
                TRSPK_GLES2_STORE(&out[k],zero_xyz,0u);
            continue;
        }
        uint32_t alpha=model->face_alphas ? 255u-model->face_alphas[f] : 255u;
        hsl16_t c=model->face_colors_c[f];
        if(alpha<=1u || c==TORIDRAWHSL16_HIDDEN)alpha=0;
        alpha<<=24;
        uint32_t colors[3];colors[0]=TRSPK_GLES2_COLOR(model->face_colors_a[f],alpha);
        if(c==TORIDRAWHSL16_FLAT || c==TORIDRAWHSL16_HIDDEN)colors[1]=colors[2]=colors[0];
        else {
            colors[1]=TRSPK_GLES2_COLOR(model->face_colors_b[f],alpha);
            colors[2]=TRSPK_GLES2_COLOR(c,alpha);
        }
        uint32_t indices[3]={(uint32_t)model->face_indices_a[f],(uint32_t)model->face_indices_b[f],(uint32_t)model->face_indices_c[f]};
        for(unsigned k=0;k<3;k++)
            TRSPK_GLES2_STORE(&out[k],world_xyz+indices[k]*3u,colors[k]);
    }
}
