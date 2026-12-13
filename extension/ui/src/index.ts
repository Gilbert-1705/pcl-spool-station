import { defineModule } from '@prusa/connect-ui/slots';

import { holdHost } from './host';
import { StationsPage } from './stations-page';
import './styles.css';

export default defineModule((host) => {
  holdHost(host);

  host.register.page('stations', StationsPage);
});
