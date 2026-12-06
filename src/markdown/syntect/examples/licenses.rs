fn main() {
    println!("Syntax definitions curated by the bat project (https://github.com/sharkdp/bat).");
    for license in two_face::acknowledgement::listing().for_syntaxes() {
        println!("\n--- {} ---\n{}", license.rel_path.display(), license.text);
    }
}
