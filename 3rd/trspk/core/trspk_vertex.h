#ifndef TRSPK_VERTEX_H
#define TRSPK_VERTEX_H

enum TRSPK_VertexFormat
{
    TRSPK_VERTEX_FORMAT_TRSPK,
    TRSPK_VERTEX_FORMAT_WEBGL1,
    TRSPK_VERTEX_FORMAT_OPENGL3_OS1,
    TRSPK_VERTEX_FORMAT_D3D9,
    TRSPK_VERTEX_FORMAT_GLES2_OS1,
    /** The WebGL1 / GLES2 renderer's: 16 bytes, int16 position and atlas
     *  tile, RGBA8, s3.11 texcoord (gles2/gles2_os1_vertex.h). */
    TRSPK_VERTEX_FORMAT_GLES2_V16,
    /** The WebGL 2 (Sailing OSRS) renderer's: GLES2 plus the face depth bias
     *  (es3/es3_os235sailing_vertex.h). */
    TRSPK_VERTEX_FORMAT_ES3_OS235SAILING,
    /** The WebGL 2 / GLES 3 (Post-TFA OSRS) renderer's world build: the
     *  16-byte COMMON vertex (es3/es3_os241tfa_vertex.h). */
    TRSPK_VERTEX_FORMAT_ES3_OS241TFA,
    /** Its 32-byte PROJECTOR vertex: the model groups' every face, and a world
     *  build's faces whose texture plane is not their own. */
    TRSPK_VERTEX_FORMAT_ES3_OS241TFA_PROJECTOR,
    /** The OpenGL (Post-TFA OSRS) renderer's world build: the ES3 COMMON
     *  vertex's 16 bytes, with its own word beside the position (a wider atlas
     *  cell: opengl3/opengl3_os241tfa_vertex.h). OpenGL (Sailing OSRS) uses
     *  OPENGL3_OS1, whose position.w already holds the depth bias. */
    TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA,
    /** Its 32-byte PROJECTOR vertex, laid out as the ES3 one: the model
     *  groups' every face, and a world build's faces off their texture plane. */
    TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_PROJECTOR,
    /** Its widget-model vertex (chatheads, the character designer): floats,
     *  because a widget's corners are projected on the CPU to screen pixels
     *  that need not fit 16 bits; drawn by the same program. */
    TRSPK_VERTEX_FORMAT_OPENGL3_OS241TFA_WIDGET,
};

#endif