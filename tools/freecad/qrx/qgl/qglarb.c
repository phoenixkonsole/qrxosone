/* GL_ARB_vertex_buffer_object under its own names for programs that call it directly instead of
 * asking for it by name (FreeCAD's PartGui, SoBrepFaceSet). The GL door library exports the core
 * functions under their GL names and the extensions only through qgl_GetProcAddress (GLEW style);
 * these forward to the door's own functions. */
void qgl_glGenBuffersARB(int n, unsigned int *buffers);
void qgl_glDeleteBuffersARB(int n, const unsigned int *buffers);
void qgl_glBindBufferARB(unsigned int target, unsigned int buffer);
void qgl_glBufferDataARB(unsigned int target, long size, const void *data, unsigned int usage);

void glGenBuffersARB(int n, unsigned int *buffers) { qgl_glGenBuffersARB(n, buffers); }
void glDeleteBuffersARB(int n, const unsigned int *buffers) { qgl_glDeleteBuffersARB(n, buffers); }
void glBindBufferARB(unsigned int target, unsigned int buffer) { qgl_glBindBufferARB(target, buffer); }
void glBufferDataARB(unsigned int target, long size, const void *data, unsigned int usage)
{
    qgl_glBufferDataARB(target, size, data, usage);
}
