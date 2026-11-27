-- B2-0：ランクサーバーの DB の利用者と DB。setup_postgres.sh が postgres で流す（何度流しても同じになる）。
--   fairarena_owner  表を作る・形を上げる（ランクサーバーの起動時と管理者の命令の --db-migrate）。DB の持ち主
--   fairarena_rw     書く（DB 係）。表を作れない
--   fairarena_ro     読むだけ（管理ページの読み取り）
--   fairarena_view   家から見る用（パスワードつき・秘密の列は見えない。view_grants.sql）
--   fairarena_test   自己試験（fairarena_test の DB の持ち主。デプロイのたびに ec2-user が走らせる）

SELECT format('CREATE ROLE %I LOGIN', r)
  FROM unnest(ARRAY['fairarena_owner', 'fairarena_rw', 'fairarena_ro', 'fairarena_view', 'fairarena_test']) AS r
 WHERE NOT EXISTS (SELECT FROM pg_roles WHERE rolname = r)\gexec

SELECT 'CREATE DATABASE fairarena OWNER fairarena_owner TEMPLATE template0 ENCODING ''UTF8'' LOCALE ''C'''
 WHERE NOT EXISTS (SELECT FROM pg_database WHERE datname = 'fairarena')\gexec
SELECT 'CREATE DATABASE fairarena_test OWNER fairarena_test TEMPLATE template0 ENCODING ''UTF8'' LOCALE ''C'''
 WHERE NOT EXISTS (SELECT FROM pg_database WHERE datname = 'fairarena_test')\gexec

-- 読むだけの利用者は、まちがって書く文を送っても断る（権限でも断るが、二重に）
ALTER ROLE fairarena_ro SET default_transaction_read_only = on;
ALTER ROLE fairarena_view SET default_transaction_read_only = on;
ALTER ROLE fairarena_view CONNECTION LIMIT 2;

-- だれでもつなげる既定をやめ、使う利用者にだけつなぐ権利を渡す
REVOKE ALL ON DATABASE fairarena FROM PUBLIC;
GRANT CONNECT ON DATABASE fairarena TO fairarena_rw, fairarena_ro, fairarena_view;
REVOKE ALL ON DATABASE fairarena_test FROM PUBLIC;

\connect fairarena
REVOKE ALL ON SCHEMA public FROM PUBLIC;
GRANT USAGE ON SCHEMA public TO fairarena_rw, fairarena_ro, fairarena_view;
-- これから fairarena_owner が作る表（ランクサーバーが起動時に作る・足す）には、自動で権限を付ける
ALTER DEFAULT PRIVILEGES FOR ROLE fairarena_owner IN SCHEMA public GRANT SELECT, INSERT, UPDATE, DELETE ON TABLES TO fairarena_rw;
ALTER DEFAULT PRIVILEGES FOR ROLE fairarena_owner IN SCHEMA public GRANT USAGE, SELECT ON SEQUENCES TO fairarena_rw;
ALTER DEFAULT PRIVILEGES FOR ROLE fairarena_owner IN SCHEMA public GRANT SELECT ON TABLES TO fairarena_ro;
