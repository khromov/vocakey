export const NET = 'Could not reach the device. Try again.';

/** The mode the device put on <html> ahead of the page (PAGE_TOP_AP / PAGE_TOP_LAN in main/provisioning.c):
 *  `ap` on the setup hotspot, `lan` on the home network, where the PIN comes first. */
export const lan = document.documentElement.classList.contains('lan');

/** A request to the device. XMLHttpRequest rather than fetch: older captive-portal web views have only the
 *  former. `done` gets the status (0 when the device could not be reached) and the body. A body is sent as a
 *  form; an empty one goes with no type, as the erase form's does on the hotspot. */
export function rq(method: string, url: string, body: string | null, done: (status: number, text: string) => void) {
  const x = new XMLHttpRequest();
  x.open(method, url);
  x.timeout = 15000;
  if (body) x.setRequestHeader('Content-Type', 'application/x-www-form-urlencoded');
  x.onreadystatechange = () => {
    if (x.readyState == 4) done(x.status, x.responseText || '');
  };
  x.send(body);
}

/** The device's JSON, or an empty object for anything else (an error page, a cut-off answer): T is what the
 *  device sends, which the caller still checks. */
export function json<T>(text: string): T {
  try {
    return JSON.parse(text) || {};
  } catch {
    return {} as T;
  }
}
