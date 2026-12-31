// The wishlist's files and rows (host/wishlist.hpp). Made-up items and names: no game data.

#include "check.hpp"
#include "host/wishlist.hpp"

using namespace mhf::host;

int main() {
    Wanted wanted;
    wanted.add_item(12, 3, "Blue ore");
    wanted.add_piece("blade", 45, "Long\tsword\n"); // separators never get into a line
    wanted.add_item(12, 2, "Blue ore");             // two recipes ask for it
    wanted.add_item(7, 1, "H\xC3\xA9rbe");
    wanted.add_piece("blade", 45, "Again");
    wanted.add_piece("gun", 45, "Bow");
    wanted.add_item(0, 5, "none"), wanted.add_item(9, 0, "none"), wanted.add_item(70000, 1, "none"), wanted.add_piece("", 1, "none");
    MHF_CHECK(wanted.items.size() == 2 && wanted.items[0].quantity == 5);
    MHF_CHECK(wanted.pieces.size() == 2 && wanted.pieces[0].name == "Long sword ");
    MHF_CHECK(parse_wanted(format_wanted(wanted)) == wanted);
    MHF_CHECK(parse_wanted(format_wanted({})) == Wanted{});

    Owned owned;
    owned.items = {{12, 4}, {7, 1}, {300, 99}};
    owned.pieces = {{{"gun", 45}, 2}};
    MHF_CHECK(parse_owned(format_owned(owned)) == owned);

    // Missing first, in the list's order; a gun is not the blade of the same number.
    const auto rows = wish_rows(wanted, owned);
    MHF_CHECK(rows.size() == 4);
    MHF_CHECK(rows[0].name == "Long sword " && rows[0].piece && !rows[0].done());
    MHF_CHECK(rows[1].name == "Blue ore" && rows[1].have == 4 && rows[1].need == 5 && !rows[1].done());
    MHF_CHECK(rows[2].name == "Bow" && rows[2].have == 1 && rows[2].done() && rows[3].done());

    // Another format, a file cut short, lines that cannot be read, Windows' line ends.
    MHF_CHECK(!parse_wanted("") && !parse_wanted("mhforever-wanted 2\nend\n") && !parse_owned(format_wanted(wanted)));
    const std::string text = format_owned(owned);
    for (std::size_t n = 0; n + 4 < text.size(); ++n) MHF_CHECK(!parse_owned(std::string_view(text).substr(0, n)));
    const auto odd = parse_wanted("mhforever-wanted 1\r\nitem\t5\t2\tFine\r\nitem\t-1\t2\tx\r\nitem\t5x\t2\tx\r\nitem\r\nother\t1\r\npiece\tblade\r\nend\r\n");
    MHF_CHECK(odd && odd->items.size() == 1 && odd->items[0].name == "Fine" && odd->pieces.empty());

    // A hunter's folder: any name, and only what a name gives.
    MHF_CHECK(hunter_key("Ana") == "416e61" && hunter_of_key("416e61") == "Ana");
    MHF_CHECK(hunter_of_key(hunter_key("../H\xC3\xA9:*")) == "../H\xC3\xA9:*");
    MHF_CHECK(hunter_key("").empty() && hunter_key("a\nb").empty() && hunter_key(std::string(65, 'a')).empty());
    for (const char *bad : {"", "4", "..", "416E61", "0a", "4g", "+1", "41/6", "416e61 "}) MHF_CHECK(!hunter_of_key(bad));
    return mhf::test::finish("host_wishlist");
}
