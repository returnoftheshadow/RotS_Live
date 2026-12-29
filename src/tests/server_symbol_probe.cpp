// A program of its own, not part of the unit tests. It defines a name in the new storage's
// namespace, which the shipped server must not contain, so the symbol check has to refuse it.

namespace rots::storage_fs {

void server_symbol_probe()
{
}

} // namespace rots::storage_fs

int main()
{
    rots::storage_fs::server_symbol_probe();
    return 0;
}
