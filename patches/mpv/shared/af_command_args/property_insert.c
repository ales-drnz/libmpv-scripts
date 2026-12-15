/* MAK_AF_COMMAND_ARGS_PATCH_V2 ─── read-only flag, always yes: a
 * successful af-command or vf-command on a lavfi-<name> filter updates the
 * arguments af and vf keep for it (patch_af_command_args.py). Without the
 * patch the property does not exist; a client reads it to know which of
 * the two it has. */
static int mp_property_af_command_saves_args(void *ctx, struct m_property *prop,
                                             int action, void *arg)
{
    return m_property_bool_ro(action, arg, true);
}


/* MAK_AF_COMMAND_ARGS_PATCH_V2 ─── read-only flag, always yes: a command
 * that a lavfi=[graph] filter or lavfi-bridge took is played again at each
 * start of its graph, kept for the filter with the same label and string
 * in the chains built later, and one sent before the graph started is
 * taken when it can be checked. */
static int mp_property_af_command_replays_graphs(void *ctx, struct m_property *prop,
                                                 int action, void *arg)
{
    return m_property_bool_ro(action, arg, true);
}
