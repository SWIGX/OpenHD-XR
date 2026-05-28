#include "app/cli.h"
#include "app/config.h"
#include "app/gargoyle.h"
#include "base/log.h"

int main(int argc, char** argv) {
  gargoyle::base::log_init();
  auto cli = gargoyle::app::parse_cli(argc, argv);
  if (!cli) {
    return cli.error();
  }

  auto settings = gargoyle::app::load_config(*cli);
  if (!settings) {
    GG_ERROR("Failed to load config: {}", settings.error());
    return 1;
  }

  gargoyle::app::Gargoyle app{*settings};
  int const result = app.run();
  GG_INFO("Main returning with code {}", result);
  return result;
}
