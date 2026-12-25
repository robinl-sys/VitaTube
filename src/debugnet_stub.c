/* The bundled libmpv was built to trace through debugnet, a library that sends
 * log messages over the network. The app does not ship it: this stands in for
 * the one function libmpv calls and throws the messages away. */
void debugNetPrintf(int level, const char *format, ...)
{
    (void)level;
    (void)format;
}
