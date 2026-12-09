# The website with the installer's firmware beside it, served by nginx (nginx.conf). CI's assemble job builds it
# from build/: the site, with the four parts and the merged image in build/firmware/, checked first. The deploy job
# runs it on CapRover at https://vocakey.dev/. The same image from a checkout:
#   tools/release.sh && (cd web && npm run build)
#   docker build -t vocakey-site web && docker run --rm -p 8080:80 vocakey-site
FROM nginx:stable-alpine
COPY nginx.conf /etc/nginx/conf.d/default.conf
COPY build /srv/site
# nginx's gzip_static serves these .gz copies, made once here and not on every request. The app part goes from
# 2.0 MB to 1.3 MB; ESP Web Tools fetches each part as any download, so the browser unpacks it.
RUN find /srv/site -type f \( -name '*.html' -o -name '*.js' -o -name '*.css' -o -name '*.json' \
        -o -name '*.svg' -o -name '*.bin' \) -exec gzip -9 -k {} + \
    && nginx -t
