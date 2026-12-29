/* core/host/remove_tree.h - deletion of a directory with everything in it. */
#ifndef OPENPETE_REMOVE_TREE_H
#define OPENPETE_REMOVE_TREE_H

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Remove a directory tree (or a file) at path, depth first, removing each link itself without following it.
 *
 * A link (a symbolic link, or a junction on Windows; openpete_paths_is_link)
 * is removed as an entry and never entered, so a link in the tree to a
 * directory outside it leaves that directory's contents alone. Entries that
 * cannot be removed (a DLL the process holds on Windows) or whose path is
 * longer than OPENPETE_PATH_MAX are left, and the
 * removal of their parents then fails.
 * @param path The tree's root.
 * @return 0 when nothing remains at path, -1 otherwise. */
int op_remove_tree(const char* path);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_REMOVE_TREE_H */
