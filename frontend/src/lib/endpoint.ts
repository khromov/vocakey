/** The host of an address: what comes after the scheme, up to the first '/'. */
export function host(v: string): string {
  return v.replace(/^\w+:\/\//, '').split('/')[0];
}

/** The host of an https:// endpoint, or '' for any other: the one server the certificate switch vouches for.
 *  The device's own test is the same prefix. */
export function tlsHost(v: string): string {
  return v.slice(0, 8) == 'https://' ? host(v) : '';
}
