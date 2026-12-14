//! The MTFRecompMP server, `server` (`server.exe` on Windows): the shared NPLN server program (`npln/rust/server`, which
//! says what its commands are) as MTFRecompMP, with the game's rules.

#[tokio::main]
async fn main() {
    npln_server::run(mtfmp_rules::PRODUCT, std::sync::Arc::new(mtfmp_rules::Rules)).await
}
